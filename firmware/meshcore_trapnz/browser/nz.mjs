// SPDX-License-Identifier: GPL-3.0-only
// Companion USB only.  Fixed UK/EU Narrow to NZ Narrow bench transition.
// The original read-only checker is built separately, without this module.
const targetProfile = "917.375 MHz · 62.5 kHz · SF7 · 4/5";
const originalProfile = "869.618 MHz · 62.5 kHz · SF8 · 4/5";
const targetCode = Constants.CommandCodes.SetRadioParams;
const le32 = x => [x&255, (x>>>8)&255, (x>>>16)&255, x>>>24];
const allowedWrite = [targetCode, ...le32(917375), ...le32(62500), 7, 5];
const applyNZ = el("apply");
let reviewed = null;

class NarrowSetup extends SpareReader {
    onFrameReceived(bytes) {
        if (bytes[0]===Constants.ResponseCodes.DeviceInfo) {
            // This command would clear client repeat. Refuse active or unknown states.
            this.repeatOff = bytes[1] >= 9 && bytes.length >= 81 && bytes[80] === 0;
        }
        if ([Constants.ResponseCodes.Ok,Constants.ResponseCodes.Err].includes(bytes[0])) {
            if (this.awaiting) this.emit(bytes[0]);
            return;
        }
        super.onFrameReceived(bytes);
    }
    async sendToRadioFrame(data) {
        const b=Array.from(data);
        if (b[0]!==targetCode) return super.sendToRadioFrame(data);
        if (!this.authorised || !this.repeatOff || b.length!==allowedWrite.length ||
            !allowedWrite.every((v,i)=>v===b[i])) throw Error("Unexpected configuration.  Nothing sent.");
        this.authorised=false;
        this.awaiting=true;
        await this.writeFrame(0x3c,data);
    }
    async readIdentity() {
        const dev=await this.query(Constants.ResponseCodes.DeviceInfo,
            ()=>this.sendCommandDeviceQuery(Constants.SupportedCompanionProtocolVersion));
        const info=await this.query(Constants.ResponseCodes.SelfInfo,()=>this.sendCommandAppStart());
        const check=inspect(dev,info);
        if(check.model!=="Xiao S3 WIO") throw Error("Expected Xiao S3 WIO.  Check the spare.");
        return {...check,power:info.txPower,model:check.model};
    }
    async update(expected) {
        const live=await this.readIdentity();
        if (!this.repeatOff || live.key!==expected.key || live.power!==expected.power ||
            live.radio!==originalProfile || live.radio!==expected.radio)
            throw Error("Identity or settings changed.  Read the spare again before applying.");
        this.authorised=true;
        try {
            await timeout(this.setRadioParams(917375,62500,7,5),5000);
            this.awaiting=false;
            const final=await this.readIdentity();
            if (final.radio!==targetProfile || final.key!==live.key || final.power!==live.power ||
                !this.repeatOff) throw Error("Read-back mismatch");
            return final;
        } catch {
            throw Error("Could not verify the change.  Read the spare again before deciding what to do.");
        } finally {
            this.authorised=false;
            this.awaiting=false;
        }
    }
}

async function configureNZ(apply) {
    if (button.disabled || (apply && (!reviewed || applyNZ.disabled))) return;
    const previous=reviewed;
    reviewed=null;
    snapshot=null;
    applyNZ.disabled=true;
    button.disabled=true;
    result.hidden=true;
    el("key").textContent="";
    show(apply ? "Checking the same spare before saving…" : "Choose the spare XIAO USB port.");
    let client,port,opened=false,value,problem,canChange=false;
    try {
        port=apply ? previous.port : await navigator.serial.requestPort({filters:vendors.map(usbVendorId=>({usbVendorId}))});
        if (!vendors.includes(port.getInfo().usbVendorId)) throw Error("Wrong USB vendor");
        await port.open({baudRate:115200});
        opened=true;
        await new Promise(done=>setTimeout(done,450));
        client=new NarrowSetup(port);
        value=apply ? await client.update(previous) : await client.readIdentity();
        canChange=client.repeatOff && value.radio===originalProfile;
    } catch (e) {
        problem=e.name==="NotFoundError" ? "No port selected." :
            !opened ? "Close other serial clients and read the spare again." : e.message;
    } finally {
        if (client) {
            try { await timeout(client.reader.cancel(),1500); } catch {}
            try { client.reader.releaseLock(); } catch {}
        }
        if (opened) {
            try { await timeout(port.close(),2500); } catch {
                problem="Could not confirm USB release.  Close this tab and use the read-only checker.";
            }
        }
        button.disabled=false;
    }
    if (problem || !value) { show(problem || "No USB reply.", "warn"); return; }
    snapshot=value;
    el("model").textContent=value.model;
    el("profile").textContent=value.radio;
    el("key").textContent=value.key;
    result.hidden=false;
    if(value.radio===targetProfile) {
        show(apply ? "NZ Narrow saved and verified · USB released" : "NZ Narrow already matches · no changes needed", "ok");
    } else if (canChange) {
        reviewed={...value,port};
        applyNZ.disabled=false;
        show("Review both profiles and the spare’s key.  Apply only to the intended spare.");
    } else {
        show("This tool requires the original 869.618 MHz narrow profile and client repeat off.  Nothing changed.","warn");
    }
}
button.onclick=()=>configureNZ(false);
applyNZ.onclick=()=>configureNZ(true);
