// SPDX-License-Identifier: GPL-3.0-only
// Parse a public plan as data.  Never forward arbitrary file contents.
export function requireThat(value, message) {
  if (!value) throw new Error(message);
}
export const pause = ms => new Promise(resolve => setTimeout(resolve, ms));
export const hex = data => Array.from(data, n => n.toString(16).padStart(2, '0')).join('');

export async function parsePlan(input) {
  requireThat(input.length <= 4096, 'Use only the public --admin-plan output.');
  const lines = input.replace(/^\uFEFF/, '').replace(/\r\n/g, '\n').trimEnd().split('\n');
  const m = /^rx begin (\d+\.\d+\.\d+\.\d+) ([1-9]\d{0,4})$/.exec(lines.shift());
  requireThat(m && +m[2] <= 65535, 'Check the rx begin line and port.');
  const oct = m[1].split('.').map(Number);
  const [a,b] = oct;
  requireThat(oct.join('.') === m[1] && oct.every(n => n <= 255) &&
    (a === 10 || (a === 192 && b === 168) || (a === 172 && b >= 16 && b <= 31)),
    'Expected a private IPv4 address.');
  requireThat(lines.pop() === 'rx status' && lines.pop() === 'rx test' && lines.length,
    'Include all numbered certificate lines followed by rx test and rx status.');
  const parts = lines.map((line, i) => {
    const part = line.split(' ')[3] || '';
    requireThat(line === 'rx ca ' + i + ' ' + part && /^[A-Za-z0-9+/]{1,64}={0,2}$/.test(part) &&
      part.length % 4 === 0 && part.length <= 64 &&
      (i === lines.length-1 || (part.length === 64 && !part.includes('='))),
      'Check the public certificate at line ' + i + '.');
    return part;
  });
  const base64 = parts.join('');
  const pem = '-----BEGIN CERTIFICATE-----\n' + parts.join('\n') + '\n-----END CERTIFICATE-----\n';
  requireThat(pem.length <= 1800 && btoa(atob(base64)) === base64, 'Invalid public certificate.');
  // Exactly the bytes that r5 through r8 rebuild, including the last line feed.
  const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(pem));
  return Object.freeze({host:m[1], port:m[2], address:m[1]+':'+m[2],
    ca:hex(new Uint8Array(digest)).slice(0,16), lines:Object.freeze(lines)});
}

export function active(reply) {
  const m = /^D5-01-r([5678]) active ([\d.]+:\d+) CA ([a-f0-9]{16}) peers=(\d+) q=(\d+) check=(-?\d+)$/.exec(reply);
  requireThat(m, 'Expected an active r5, r6, r7 or r8 gateway.  Inspect status before continuing.');
  return {revision:m[1], address:m[2], ca:m[3], peers:+m[4], queue:+m[5], check:+m[6]};
}

export class ReplyTimeout extends Error {}
export class Change {
  constructor(request, plan, progress, sleep = pause, now = () => performance.now()) {
    this.request = request;
    this.plan = plan;
    this.progress = progress;
    this.sleep = sleep;
    this.now = now;
  }

  async stage() {
    const p = this.plan;
    this.before = active(await this.request('rx status'));
    requireThat(!this.before.queue, 'Pending records.  Drain them before changing the receiver.');
    requireThat(this.before.address !== p.address || this.before.ca !== p.ca,
      'The receiver and certificate already match.  No change needed.');
    this.deadline = this.now()+570000;
    const begin = await this.request('rx begin '+p.host+' '+p.port);
    requireThat(begin === 'RX editing '+p.address+' for 10 min, q=0', 'Setup refused or queue changed.  Check status.');
    this.staged = true;
    if (this.before.ca !== p.ca) {
      for (const [i,line] of p.lines.entries()) {
        this.progress('Sending certificate line '+(i+1)+' of '+p.lines.length);
        let result;
        try { result = await this.ask(line); }
        catch (error) {
          if (!(error instanceof ReplyTimeout)) throw error;
          this.progress('Reply missing.  Repeating the same certificate line once.');
          result = await this.ask(line);
        }
        requireThat(result === 'RX CA lines='+(i+1), 'Certificate line count mismatch.  Stop and cancel.');
      }
    }
    this.progress('Testing HTTPS from the gateway.  No change saved.');
    requireThat(await this.ask('rx test') === 'RX testing, use rx status', 'Test did not start.');
    const result = await this.poll();
    this.code = this.confirmation(result);
    this.progress('Receiver verified.  Compare the destination and CA before saving.');
  }

  async ask(command) {
    requireThat(this.now() < this.deadline, 'Time limit reached.  Check status again.');
    return this.request(command);
  }

  async poll() {
    for (let i=0; i<12; i++) {
      await this.sleep(4000);
      const status = await this.ask('rx status');
      if (!status.startsWith('RX testing ')) return status;
    }
    throw new Error('Still testing.  Check status before continuing.');
  }

  confirmation(reply) {
    const p = this.plan;
    const start = 'RX verified '+this.before.address+' -> '+p.address+' CA '+p.ca+' q=0 confirm: rx apply ';
    requireThat(reply.startsWith(start) && /^[0-9a-f]{8}$/.test(reply.slice(start.length)),
      'Test failed, destination changed or queue nonempty.  Nothing approved.');
    return reply.slice(start.length);
  }

  async apply() {
    const code = this.code;
    this.code = null;
    requireThat(code && this.confirmation(await this.ask('rx status')) === code,
      'Verification changed.  No change submitted.');
    // Never retry a save.  If its response is lost, read status separately.
    this.staged = false;
    this.submitted = true;
    requireThat(await this.ask('rx apply '+code) === 'RX saved '+this.plan.address+' q=0',
      'Save unconfirmed.  Check status.');
    this.progress('Saved.  Running a fresh HTTPS check.');
    requireThat(await this.ask('rx check') === 'RX checking active receiver, use rx status',
      'Saved.  Run rx check manually.');
    const current = active(await this.poll());
    requireThat(current.address === this.plan.address && current.ca === this.plan.ca &&
      current.check === 200 && current.peers === this.before.peers &&
      current.revision === this.before.revision, 'Saved.  Check the active receiver and gateway.');
    this.progress('Saved and checked.  '+current.address+' · CA '+current.ca+' · check=200');
  }
}
