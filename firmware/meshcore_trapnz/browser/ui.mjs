// SPDX-License-Identifier: GPL-3.0-only
import {Change, parsePlan, active, hex, requireThat} from './flow.mjs';
import {repeaters, makeRadio, bounded} from './radio.mjs';
import WebBleConnection from './client/src/connection/web_ble_connection.js';

const el = id => document.getElementById(id);
const progress = message => el('message').textContent = message;
let client, peers=[], ask, pending, busy=false, opened=false;
let stagedHere=false;

function controls() {
  const ready = !!client && !!peers.length;
  el('connect').disabled = busy || opened || !el('inbox').checked;
  el('gateway').disabled = busy || !ready || !!ask;
  el('login').disabled = busy || !ready || !!ask || !el('identity').checked;
  el('password').disabled = busy || !ready || !!ask;
  el('identity').disabled = busy || !ready || !!ask;
  el('status').disabled = busy || !ask;
  el('config').disabled = el('file').disabled = busy || !ask || stagedHere;
  el('test').disabled = busy || !ask || stagedHere;
  el('approve').disabled = busy || !pending?.code;
  el('apply').disabled = busy || !pending?.code || !el('approve').checked;
  el('cancel').disabled = busy || !ask || !stagedHere;
}

function run(id, task) {
  el(id).onclick = async () => {
    if (busy || el(id).disabled) return;
    busy=true;
    controls();
    try { await task(); }
    catch(e) {
      if (pending) pending.code=null;
      el('approve').checked=false;
      let note = pending?.submitted ? 'Save attempted.  Read status before retrying.  ' : '';
      progress(note+(e instanceof Error ? e.message : 'Command failed.  Check login and status.'));
    } finally {
      busy=false;
      controls();
    }
  };
}

function showKey() {
  el('identity').checked=false;
  el('password').value='';
  el('key').textContent=hex(peers[el('gateway').selectedIndex].publicKey);
  controls();
}
function other(packet) {
  const m = packet.contactMessage || packet.channelMessage || packet.channelData;
  const from = m?.pubKeyPrefix ? hex(m.pubKeyPrefix) : 'Channel '+(m?.channelIdx ?? '?');
  const body = (m?.text ?? JSON.stringify(m?.payload || m?.data || 'Binary message'))
    .replace(/rx (apply|move) \S+/ig,'[confirmation hidden]');
  el('other').hidden=false;
  el('messages').textContent+=from+' · '+body+'\n';
}

run('connect', async () => {
  requireThat(navigator.bluetooth,'Use Chrome or Edge on a laptop with Bluetooth enabled.');
  progress('Choose the administrator companion.');
  client=await WebBleConnection.open();
  requireThat(client,'No companion selected.');
  opened=true;
  client.on('disconnected',()=>{
    client=null;
    ask=pending=null;
    el('password').value='';
    progress('Companion disconnected.  Reload this page and read status.');
    controls();
  });
  await bounded(new Promise(resolve=>client.once('connected',resolve)),18000);
  const me=await bounded(client.getSelfInfo(5000),6000);
  el('companion').textContent=me.name+' · '+hex(me.publicKey).slice(0,12);
  peers=repeaters(await bounded(client.getContacts(),30000));
  requireThat(peers.length,'No unambiguous repeaters.  Check contacts in the official app.');
  el('gateway').replaceChildren(...peers.map((c,i)=>new Option(c.advName+' · '+hex(c.publicKey).slice(0,12),i)));
  showKey();
  progress('Choose the repeater.  Compare its full public key with your trusted record.');
});
el('gateway').onchange=showKey;
for(const id of ['inbox','identity','approve']) el(id).onchange=controls;
el('disconnect').onclick=()=>{client?.close(); location.reload();};
window.addEventListener('pagehide',()=>{el('password').value=''; client?.close();});
window.addEventListener('pageshow', event=>{if(event.persisted) location.reload();});

function report(reply) {
  const state=reply.split(' confirm:')[0];
  el('current').textContent=state;
  if (reply.startsWith('D5-01-') && reply.includes(' active ')) {
    stagedHere=false;
    pending=null;
  }
  progress('Status received.  No save requested by this check.');
}
run('login',async()=>{
  const device=client;
  const key=peers[el('gateway').selectedIndex].publicKey;
  const password=el('password').value;
  el('password').value='';
  if (password) {
    requireThat(/^[\x20-\x7e]{1,15}$/.test(password),'Use a supported MeshCore administrator password or log in with the official app first.');
    progress('Requesting administrator access.');
    await bounded(device.login(key,password,7000),40000);
  }
  const send = makeRadio(device,key,other,()=>device===client);
  progress('Reading receiver status.');
  const reply=await send('rx status');
  requireThat(device===client && /^(D5-01-r[567] |RX )/.test(reply),'Unexpected status.  Check your gateway.');
  ask=send;
  report(reply);
});
run('status',async()=>report(await ask('rx status')));
el('file').onchange=async()=>{
  const f=el('file').files[0];
  el('config').value='';
  if (!f || f.size>4096) return progress('Choose the short public plan text file.');
  el('config').value=await f.text();
};
run('test',async()=>{
  el('approve').checked=false;
  const p=await parsePlan(el('config').value);
  const preview=p.address+' · CA '+p.ca;
  el('target').textContent=preview;
  if (!confirm('Compare with the receiver console before testing.\n'+preview+
    '\n\nStart a temporary change?  Delivery pauses during testing.')) return;
  const change=new Change(ask,p,progress);
  pending=change;
  try { await change.stage(); }
  finally {
    stagedHere=change.staged;
    if (change.before) el('current').textContent='From '+change.before.address+' · CA '+change.before.ca;
  }
});
run('cancel',async()=>{
  pending.code=null;
  requireThat(await ask('rx cancel')==='RX cancelled, active receiver unchanged','Cancel unconfirmed.  Read status.');
  stagedHere=false;
  pending=null;
  el('target').textContent='';
  progress('Cancelled.  Previous receiver retained.');
});
run('apply',async()=>{
  const change=pending;
  if (!confirm('Save '+change.plan.address+' · CA '+change.plan.ca+' on this gateway?')) return;
  el('approve').checked=false;
  try {
    await change.apply();
    el('current').textContent='Active · '+change.plan.address+' · CA '+change.plan.ca;
  } finally {
    stagedHere=change.staged;
  }
});
controls();
