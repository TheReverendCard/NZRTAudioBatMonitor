// SPDX-License-Identifier: GPL-3.0-only
import {requireThat, hex, pause, ReplyTimeout} from './flow.mjs';

// MeshCore.js uses the first six bytes on the wire for a direct text message.
export function repeaters(contacts) {
  const valid = contacts.filter(c => c.publicKey?.length === 32);
  return valid.filter(c => c.type === 2 && valid.filter(other =>
    hex(other.publicKey.slice(0,6)) === hex(c.publicKey.slice(0,6))).length === 1);
}

export async function bounded(promise, ms) {
  let timer;
  try {
    return await Promise.race([promise, new Promise((_,reject) => {
      timer = setTimeout(() => reject(new Error('Bluetooth timeout.  Reconnect and read status.')),ms);
    })]);
  } finally { clearTimeout(timer); }
}

export function makeRadio(client, key, onOther, alive) {
  const prefix = hex(key.slice(0,6));
  let serial = crypto.getRandomValues(new Uint16Array(1))[0]%1296;
  let last = 0;
  return async command => {
    const tag = (serial++ % 1296).toString(36).padStart(2,'0')+'|';
    // Keep timestamps distinct even with companions using the application clock.
    await pause(Math.max(0, last+1200-Date.now()));
    requireThat(alive(), 'Disconnected.  Read gateway status before retrying.');
    last=Date.now();
    const sent = await bounded(client.sendTextMessage(key,tag+command,1),5000);
    const timeout = Math.min(45000,Math.max(15000,(sent.estTimeout||0)+5000));
    const end = performance.now()+timeout;
    while (performance.now()<end) {
      await pause(450);
      requireThat(alive(), 'Disconnected.  Read gateway status before retrying.');
      const packet = await bounded(client.syncNextMessage(),4000);
      if (!packet) continue;
      const msg = packet.contactMessage;
      if (msg?.txtType === 1 && hex(msg.pubKeyPrefix) === prefix &&
          msg.text.startsWith(tag)) return msg.text.slice(3).replace(/\0+$/,'');
      // A companion has a single consumptive inbox.  Preserve other replies in
      // the page for review, without exposing any old confirmation codes.
      onOther(packet);
    }
    throw new ReplyTimeout('No matching gateway reply.  Inspect status before continuing.');
  };
}
