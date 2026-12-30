// SPDX-License-Identifier: GPL-3.0-only
// Offline integration test across the bundled MeshCore.js Web Serial transport.
import {readFileSync} from "node:fs";
import assert from "node:assert/strict";
import {createHash} from "node:crypto";
const page=readFileSync(process.argv[2]||"XIAO-NZ.html","utf8").replaceAll("\r\n","\n");
const js=page.split('<script type="module">')[1].split('</script>')[0];
assert.ok(page.includes("sha256-"+createHash("sha256").update(js).digest("base64")));
let actions=[], mode="good", writerLocked=false, copied="";
const nodes=Object.fromEntries([...page.matchAll(/ id="([^"]+)"/g)].map(([,id])=>[id,{hidden:true,textContent:""}]));
globalThis.document={getElementById:id=>nodes[id]};
const enc=s=>Array.from(new TextEncoder().encode(s));
const pad=(text,size)=>[...enc(text),...Array(size-text.length).fill(0)];
const u32=n=>[n&255,(n>>>8)&255,(n>>>16)&255,n>>>24];
const pub=Array.from({length:32},(_,i)=>i+1);
let saved=false;
const radio=()=>({
    getInfo:()=>({usbVendorId:mode==="cp210"?0x10c4:0x303a}),
    addEventListener(){},
    async open({baudRate}){
        assert.equal(baudRate,115200);
        actions.push("open");
        let input;
        this.readable=new ReadableStream({start(c){input=c;}});
        this.writable=new WritableStream({
            write(bytes) {
                assert.equal(bytes[0],60);
                assert.equal(bytes[1]+bytes[2]*256,bytes.length-3);
                let code=bytes[3];
                actions.push(code);
                if(mode==="silent")return;
                assert.ok([22,1,11].includes(code));
                if (code===11) {
                    assert.deepEqual(Array.from(bytes).slice(3), [11, ...u32(917375), ...u32(62500), 7, 5]);
                    saved = mode!=="ignore";
                    input.enqueue(new Uint8Array([62,1,0,0]));
                    return;
                }
                let data=code===22
                    ?[13,14,20,5,...u32(123456),...pad("17 Dec 2026",12),...pad(mode==="wrong"?"Other board":"Xiao S3 WIO",40),...pad("1.19.0",20),mode==="repeat"?1:0,0]
                    :[5,1,14,22,...(mode==="badkey"?Array(32).fill(0):mode==="swap"?pub.slice().reverse():pub),...Array(12).fill(0),
                      ...u32(saved?917375:869618),...u32(62500),saved?7:8,5,...enc("Spare <b>")];
                input.enqueue(new Uint8Array([62,data.length,0,...data.slice(0,4)]));
                input.enqueue(new Uint8Array(data.slice(4)));
            }
        });
    },
    async close(){
        assert.equal(this.readable.locked,false);
        writerLocked=this.writable.locked;
        actions.push("closed");
    }
});
const nav={serial:{async requestPort({filters}){
    assert.ok(filters.every(f=>[0x303a,0x2886].includes(f.usbVendorId)));
    if(mode==="cancel")throw new DOMException("cancel","NotFoundError");
    return radio();
}},clipboard:{async writeText(s){copied=s;}}};
Object.defineProperty(globalThis,"navigator",{value:nav});
const wait=globalThis.setTimeout;
globalThis.setTimeout=(fn,ms,...args)=>wait(fn,ms<1000?1:100,...args);
await import("data:text/javascript;base64,"+Buffer.from(js).toString("base64"));
await Promise.all([nodes.connect.onclick(),nodes.connect.onclick()]);
assert.deepEqual(actions,["open",22,1,"closed"]);
assert.equal(writerLocked,false);
assert.equal(nodes.result.hidden,false,nodes.status.textContent);
assert.equal(nodes.model.textContent,"Xiao S3 WIO");
assert.equal(nodes.profile.textContent,"869.618 MHz · 62.5 kHz · SF8 · 4/5");
assert.equal(nodes.key.textContent,Buffer.from(pub).toString("hex"));
assert.equal(nodes.apply.disabled,false);
mode="swap";
await nodes.apply.onclick();
assert.equal(actions.includes(11),false);
assert.equal(nodes.apply.disabled,true);
mode="repeat";
await nodes.connect.onclick();
assert.equal(nodes.apply.disabled,true);
assert.equal(actions.includes(11),false);
mode="ignore";
await nodes.connect.onclick();
await nodes.apply.onclick();
assert.ok(nodes.status.textContent.includes("Could not verify"));
assert.equal(nodes.apply.disabled,true);
mode="good";actions=[];
await nodes.connect.onclick();
assert.equal(actions.includes(11),false);
await Promise.all([nodes.apply.onclick(),nodes.apply.onclick()]);
assert.deepEqual(actions,["open",22,1,"closed","open",22,1,11,22,1,"closed"]);
assert.equal(nodes.result.hidden,false,nodes.status.textContent);
assert.equal(nodes.profile.textContent,"917.375 MHz · 62.5 kHz · SF7 · 4/5");
assert.ok(nodes.status.textContent.includes("saved and verified"));
assert.equal(nodes.apply.disabled,true);
await nodes.connect.onclick();
assert.equal(nodes.apply.disabled,true);
assert.equal(actions.filter(x=>x===11).length,1);
console.log("PASS · explicit USB apply, exact profile, same key, repeat guard, changed board, read-back mismatch, double-click, already matched.");
