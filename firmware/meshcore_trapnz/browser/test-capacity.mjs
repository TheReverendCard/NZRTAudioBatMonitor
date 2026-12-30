// SPDX-License-Identifier: GPL-3.0-only
// Node 18+, no dependencies. Run the self-contained planner with a minimal DOM.
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
import {runInNewContext} from "node:vm";
const html = readFileSync(new URL("./Line-Capacity.html",import.meta.url),"utf8");
const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)];
assert.equal(scripts.length,1);
assert.doesNotMatch(html, /(?:https?:\/\/|\bfetch\(|XMLHttpRequest|navigator\.)/);
const ui = new Map();
function element() {
  return {children:[],style:{},append(el){this.children.push(el)},
    replaceChildren(){this.children=[]},addEventListener(name,fn){this[name]=fn}};
}
for (const [,id] of html.matchAll(/\bid="([^"]+)"/g)) {
  assert.ok(!ui.has(id));
  ui.set(id,element());
}
const get = id => ui.get(id);
const fields=[];
for (const [tag,id] of html.matchAll(/<input [^>]*id="(\w+)"[^>]*>/g)) {
  const field=get(id);
  const value=tag.match(/value="([^"]+)"/)?.[1] ?? "";
  Object.assign(field,{id,value,defaultValue:value,labels:[{textContent:id}],
    validity:{valid:true},required:tag.includes("required")});
  Object.defineProperty(field,"valueAsNumber",{get(){return Number(this.value)}});
  fields.push(field);
}
assert.equal(fields.length,10);
const document = {getElementById:get,querySelectorAll:q=>q==="input"?fields:[],createElement:element};
const estimate=runInNewContext(scripts[0][1]+"\nestimate;",{document},{timeout:3000});
const p=Object.fromEntries(fields.map(f=>[f.id,f.value==="" ? null : Number(f.value)]));
const example = estimate(p);
assert.equal(example.events,14500);
assert.equal(example.bytes,528000);
assert.equal(example.seconds,127.232);
assert.equal(example.fit,null);
assert.equal(example.drain,null);
assert.equal(estimate({...p,days:30}).bytes,2000000);
assert.equal(estimate({...p,hours:1}).duty.toFixed(3),"3.534");
assert.equal(estimate({...p,hours:5,days:1,extra:0}).events,2500);
assert.equal(estimate({...p,burst:1,nodes:101}).seconds,0.508928);
assert.equal(estimate({...p,burst:0}).seconds,0);
assert.equal(estimate({...p,budget:515}).fit,499);
assert.equal(estimate({...p,budget:516}).fit,500);
assert.equal(estimate({...p,budget:0}).fit,0);
assert.equal(estimate({...p,nodes:360,rate:1}).drain,Infinity);
assert.equal(estimate({...p,rate:0}).drain,Infinity);
assert.equal(estimate({...p,nodes:360,rate:2}).drain,360*29);
assert.equal(estimate({...p,nodes:4096}).events,4096*29);
assert.throws(()=>estimate({...p,nodes:Number.MAX_SAFE_INTEGER}), /too large/);
assert.equal(get("results").hidden,false);
assert.equal(get("rows").children.length,4);
assert.equal(get("limit").textContent,"Unmeasured");
const change=(id,value)=>{get(id).value=String(value);get(id).input()};
change("nodes",501);
assert.equal(get("rows").children.length,5);
assert.equal(get("rows").children[3].className,"selected");
change("days",30);
assert.match(get("status").textContent,/1.5 MiB/);
change("budget",0);
assert.match(get("status").textContent,/shortfall/);
change("hours",0.01);
assert.match(get("status").textContent,/all or more/);
change("rate",0);
assert.equal(get("drain").textContent,"Cannot catch up");
change("nodes","");
assert.ok(get("results").hidden);
assert.match(get("error").textContent,/nodes/);
get("reset").click();
assert.equal(get("results").hidden,false);
assert.equal(get("rows").children.length,4);
assert.equal(get("rate").value,"");
console.log("Capacity calculations and offline controls passed");
