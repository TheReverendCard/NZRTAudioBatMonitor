// SPDX-License-Identifier: GPL-3.0-only
// Run with node --test test.mjs.  Synthetic replies only.
import test from 'node:test';
import assert from 'node:assert/strict';
import {active, Change, ReplyTimeout, parsePlan, hex} from './flow.mjs';
import {makeRadio, repeaters} from './radio.mjs';
import {createHash} from 'node:crypto';

const rows=['Q'.repeat(64),'aGVsbG8='];
const input=['rx begin 192.168.5.2 8771',...rows.map((s,i)=>'rx ca '+i+' '+s),'rx test','rx status'].join('\n');
const p=await parsePlan(input);
const old='10.0.0.3:8771';
const oldCA='1122334455667788';
const before='D5-01-r5 active '+old+' CA '+oldCA+' peers=1 q=0 check=200';
const after=before.replace(old,p.address).replace(oldCA,p.ca);
const verified='RX verified '+old+' -> '+p.address+' CA '+p.ca+' q=0 confirm: rx apply abcdef12';

function make(responses, now) {
  const sent=[];
  const change=new Change(async cmd=>{
    sent.push(cmd);
    const value=responses.shift();
    assert.ok(value,'Unexpected command');
    if (value instanceof Error) throw value;
    return value;
  },p,()=>{},async()=>{},now);
  return {change,sent};
}
const edit='RX editing '+p.address+' for 10 min, q=0';
const testing='RX testing, use rx status';
const sequence=[before,edit,'RX CA lines=1','RX CA lines=2',testing,verified];
test('normalise CRLF and rebuild the exact LF certificate fingerprint',async()=>{
  const expected=createHash('sha256').update('-----BEGIN CERTIFICATE-----\n'+rows.join('\n')+'\n-----END CERTIFICATE-----\n').digest('hex');
  assert.equal(p.ca,expected.slice(0,16));
  assert.deepEqual(await parsePlan(input.replaceAll('\n','\r\n')+'\r\n'),p);
});
test('support r5 through r8 and reject unknown revisions before staging',async()=>{
  for (const revision of ['5','6','7','8']) {
    const current=before.replace('r5','r'+revision);
    assert.equal(active(current).revision,revision);
  }
  for (const revision of ['4','9','80','8-beta']) {
    const {change,sent}=make([before.replace('r5','r'+revision)]);
    await assert.rejects(()=>change.stage(),/Expected an active/);
    assert.deepEqual(sent,['rx status']);
  }
});
test('accept r7 through review and verify its revision after saving',async()=>{
  const r7=text=>text.replace('D5-01-r5','D5-01-r7');
  for (const result of [r7(after),after]) {
    const {change}=make([...sequence.map(r7),verified,'RX saved '+p.address+' q=0',
      'RX checking active receiver, use rx status',result]);
    await change.stage();
    if (result===after) await assert.rejects(()=>change.apply(),/Check the active receiver/);
    else await change.apply();
  }
});
test('reject arbitrary instructions, non-private targets and malformed or reordered lines',async()=>{
  for (const bad of [input+'\nrx apply abcdef12',input.replace('192.168','203.0'),
      input.replace('rx test','rx move'),input.replace('ca 0','ca 1'),
      input.replace('8771','65536'),input.replace('QQ','Q '),input.replace('rx status','rx status\nrx test')])
    await assert.rejects(()=>parsePlan(bad));
});
test('stage, wait for review, re-check and apply once, then demand a fresh proof',async()=>{
  const {change,sent}=make([...sequence,verified,'RX saved '+p.address+' q=0',
    'RX checking active receiver, use rx status','RX testing '+p.address,after]);
  await change.stage();
  assert.deepEqual(sent,['rx status',...input.split('\n')]);
  await change.apply();
  assert.deepEqual(sent.slice(-5),['rx status','rx apply abcdef12','rx check','rx status','rx status']);
  await assert.rejects(()=>change.apply());
  assert.equal(sent.filter(s=>s.startsWith('rx apply')).length,1);
});
test('only retry a missing CA acknowledgement, with identical data',async()=>{
  const {change,sent}=make([before,edit,new ReplyTimeout(),...sequence.slice(2)]);
  await change.stage();
  assert.equal(sent[2],sent[3]);
  assert.deepEqual(sent,['rx status',input.split('\n')[0],p.lines[0],p.lines[0],p.lines[1],'rx test','rx status']);
});
test('reject pending, duplicate, failed, wrong gateway, address or CA',async()=>{
  for (const responses of [
    [before.replace('q=0','q=1')],[after],[before,edit,'RX CA lines=2'],
    ...['RX failed',verified.replace(old,'10.0.0.8:8771'),verified.replace(p.ca,oldCA),
        verified.replace(p.address,old),verified.replace('q=0','q=1'),verified.replace('apply','move')]
        .map(x=>[...sequence.slice(0,-1),x])]) {
    const {change,sent}=make(responses);
    await assert.rejects(()=>change.stage());
    assert.ok(!sent.some(s=>/^rx (apply|move)/.test(s)));
  }
});
test('verification changes, expiry or a newly pending record prevent save',async()=>{
  for (const reply of [verified.replace('abcdef12','abcdef13'),verified.replace('q=0','q=1'),verified.replace('apply','move'),null]) {
    let time=0;
    const {change,sent}=make([...sequence,reply],()=>time);
    await change.stage();
    if (!reply) time=600001;
    await assert.rejects(()=>change.apply());
    assert.ok(!sent.some(s=>/^rx (apply|move)/.test(s)));
  }
});
test('a lost save response is never retried',async()=>{
  const {change,sent}=make([...sequence,verified,new ReplyTimeout()]);
  await change.stage();
  await assert.rejects(()=>change.apply());
  await assert.rejects(()=>change.apply());
  assert.equal(sent.filter(s=>s.startsWith('rx apply')).length,1);
});
test('omit certificate messages when trust is unchanged',async()=>{
  const {change,sent}=make([before.replace(oldCA,p.ca),edit,testing,verified]);
  await change.stage();
  assert.ok(!sent.some(s=>s.startsWith('rx ca')));
});
test('require unique prefix and filter other senders, channels and stale replies',async()=>{
  const key=new Uint8Array(32).fill(4);
  const peer={publicKey:key,type:2};
  const conflict=key.slice(); conflict[10]=1;
  assert.deepEqual(repeaters([peer,{publicKey:conflict,type:1}]),[]);
  assert.deepEqual(repeaters([peer]),[peer]);
  const other=[];
  let tag;
  let count=0;
  const client={
    async sendTextMessage(k,text,type) {
      assert.equal(hex(k),hex(key));
      assert.equal(type,1);
      assert.match(text,/^[a-z0-9]{2}\|rx status$/);
      tag=text.slice(0,3);
      return {estTimeout:500};
    },
    async syncNextMessage() {
      count++;
      if (count===1) return {channelMessage:{text:tag+before}};
      return {contactMessage:{txtType:1,pubKeyPrefix:count===2?new Uint8Array(6):key.slice(0,6),
        text:(count===3?'XX|':tag)+before}};
    }
  };
  const ask=makeRadio(client,key,pkt=>other.push(pkt),()=>true);
  assert.equal(await ask('rx status'),before);
  assert.equal(other.length,3);
});
