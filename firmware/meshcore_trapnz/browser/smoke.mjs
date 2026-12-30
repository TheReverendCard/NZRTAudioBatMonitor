// SPDX-License-Identifier: GPL-3.0-only
// Simulate the browser and GATT boundary.  Exercise the generated client itself.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {createHash} from 'node:crypto';
import {parsePlan} from './flow.mjs';
const page=readFileSync(process.argv[2] || 'Receiver-Setup.html','utf8').replaceAll('\r\n','\n');
const js=page.split('<script type="module">')[1].split('</script>')[0];
assert.ok(page.includes('sha256-'+createHash('sha256').update(js).digest('base64')));
const nodes=new Map([...page.matchAll(/ id="([^"]+)"/g)].map(([,id])=>[id,{
  value:'',textContent:'',checked:false,selectedIndex:0,replaceChildren(...options) { this.options=options; }
}]));
const get=id=>{assert.ok(nodes.has(id),id);return nodes.get(id);};
globalThis.document={getElementById:get};
globalThis.window={addEventListener(){}};
globalThis.Option=class {constructor(label){this.label=label;}};
globalThis.confirm=()=>true;
const wait=globalThis.setTimeout;
// Accelerate the pacing delays, leave API timeout guards intact.
globalThis.setTimeout=(fn,n,...args)=>wait(fn,n<=1200?1:n,...args);
const enc=t=>Array.from(new TextEncoder().encode(t));
const zero=n=>Array(n).fill(0);
const key=Array(32).fill(17);
const planText='rx begin 10.0.0.2 8771\nrx ca 0 aGVsbG8=\nrx test\nrx status';
const plan=await parsePlan(planText);
const active='D5-01-r5 active 10.0.0.1:8771 CA 0000111122223333 peers=0 q=0 check=200';
const candidate='RX verified 10.0.0.1:8771 -> '+plan.address+' CA '+plan.ca+' q=0 confirm: rx apply 0123abcd';
const saved=active.replace('10.0.0.1:8771',plan.address).replace('0000111122223333',plan.ca);
const steps=[
  ['rx status',active],['rx status',active],['rx begin 10.0.0.2 8771','RX editing 10.0.0.2:8771 for 10 min, q=0'],
  ['rx ca 0 aGVsbG8=','RX CA lines=1'],['rx test','RX testing, use rx status'],
  ['rx status',candidate],['rx status',candidate],['rx apply 0123abcd','RX saved 10.0.0.2:8771 q=0'],
  ['rx check','RX checking active receiver, use rx status'],['rx status',saved]
];
let notify,reply;
const uuid=n=>'6e40000'+n+'-b5a3-f393-e0a9-e50e24dcca9e';
const emit=bytes=>notify({target:{value:new DataView(Uint8Array.from(bytes).buffer)}});
const rx={uuid:uuid(2),async writeValue(frame){
  switch(frame[0]){
    case 22: return emit([13,1,...zero(18),...enc('companion')]);
    case 1: return emit([5,...zero(56),...enc('Fake')]);
    case 4:
      emit([2,1,0,0,0]);
      emit([3,...key,2,0,0,...zero(64),...enc('Repeater'),...zero(24+16)]);
      return emit([4,...zero(4)]);
    case 26:
      assert.equal(new TextDecoder().decode(frame.slice(33)),'demo');
      emit([6,...zero(9)]);
      return emit([133,0,...key.slice(0,6)]);
    case 2:{
      const text=new TextDecoder().decode(frame.slice(13));
      assert.deepEqual(Array.from(frame.slice(7,13)),key.slice(0,6));
      assert.equal(frame[1],1);
      const [cmd,result]=steps.shift();
      assert.equal(text.slice(3),cmd);
      reply=text.slice(0,3)+result;
      return emit([6,...zero(9)]);
    }
    case 10: {
      assert.ok(reply);
      const data=[16,...zero(3),...key.slice(0,6),0,1,...zero(4),...enc(reply)];
      reply=null;
      return emit(data);
    }
    default:throw new Error('Unexpected opcode');
  }
}};
const tx={uuid:uuid(3),async startNotifications(){},addEventListener(_,cb){notify=cb;}};
const fake={addEventListener(){},gatt:{async connect(){return {
  async getPrimaryService(){return {getCharacteristics:async()=>[rx,tx]};}
};}}};
Object.defineProperty(navigator,'bluetooth',{value:{requestDevice:async()=>fake}});
await import('data:text/javascript;base64,'+Buffer.from(js).toString('base64'));
const click=async id=>{assert.equal(get(id).disabled,false,id+' '+get('message').textContent);await get(id).onclick();};
const tick=id=>{get(id).checked=true;get(id).onchange();};
tick('inbox');
await click('connect');
assert.equal(get('key').textContent,'11'.repeat(32));
tick('identity');
get('password').value='demo';
await click('login');
assert.equal(get('password').value,'');
assert.equal(get('current').textContent,active,get('message').textContent);
get('config').value=planText;
await click('test');
assert.equal(steps.length,4);
assert.equal(get('apply').disabled,true);
assert.ok(![...nodes.values()].some(n=>n.textContent.includes('0123abcd')));
tick('approve');
await click('apply');
assert.equal(steps.length,0);
assert.match(get('message').textContent,/Saved and checked/);
console.log('Generated UI, MeshCore.js, simulated BLE login, review, save and check passed.');
