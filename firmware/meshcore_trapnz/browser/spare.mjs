// SPDX-License-Identifier: GPL-3.0-only
// The two allowed companion queries read device metadata and self info.
import WebSerialConnection from "./client/src/connection/web_serial_connection.js";
import Constants from "./client/src/constants.js";
const el = id => document.getElementById(id);
const button = el("connect"), result = el("result"), statusLine = el("status");
const vendors = [0x303a, 0x2886];
const show = (s, tone="") => { statusLine.textContent = s; statusLine.className = tone; };
let snapshot = null;

function timeout(p, ms) {
    let timer;
    return Promise.race([p, new Promise((_, reject) => {
        timer = setTimeout(() => reject(Error("No USB companion reply.  Check the firmware role and close other serial tabs.")), ms);
    })]).finally(() => clearTimeout(timer));
}

class SpareReader extends WebSerialConnection {
    // Handle the handshake explicitly so a disconnect can never re-open a port.
    async onConnected() {}
    async sendToRadioFrame(bytes) {
        const [code] = bytes;
        if (code !== Constants.CommandCodes.DeviceQuery && code !== Constants.CommandCodes.AppStart)
            throw Error("Read-only session.");
        return super.sendToRadioFrame(bytes);
    }
    onFrameReceived(bytes) {
        const [code] = bytes;
        if ((code === Constants.ResponseCodes.SelfInfo && bytes.length >= 58) ||
            (code === Constants.ResponseCodes.DeviceInfo && bytes.length >= 21))
            super.onFrameReceived(bytes);
    }
    // Use upstream serial framing and response handlers with finite deadlines.
    async query(code, send) {
        const reply = new Promise(resolve => this.once(code, resolve));
        await timeout(send(), 2500);
        return timeout(reply, 5000);
    }
}

function inspect(device, self) {
    if (self.type !== Constants.AdvType.Chat) throw Error("Expected a Companion USB radio.");
    const key = Array.from(self.publicKey, n => n.toString(16).padStart(2,"0")).join("");
    if (!/^[a-f0-9]{64}$/.test(key) || /^(00|ff){32}$/.test(key)) throw Error("Invalid public key.");
    const model = device.manufacturerModel.split("\0")[0].slice(0,40).trim();
    if (!/xiao/i.test(model) || !/s3/i.test(model) || !/wio/i.test(model)) throw Error("The companion did not report a XIAO S3 model.  Check the board and firmware.");
    const {radioFreq:f, radioBw:b, radioSf:s, radioCr:c} = self;
    if (f<150000 || f>2500000 || b<7000 || b>500000 || s<5 || s>12 || c<5 || c>8)
        throw Error("Invalid radio settings in USB reply.");
    return {model, key, radio: (f/1000).toFixed(3)+" MHz · "+b/1000+" kHz · SF"+s+" · 4/"+c};
}

async function readSpare() {
    if (button.disabled) return;
    snapshot = null;
    button.disabled = true;
    result.hidden = true;
    el("key").textContent = "";
    show("Select the spare XIAO in the USB chooser.");
    let port, client, opened = false, value, problem;
    try {
        port = await navigator.serial.requestPort({filters: vendors.map(usbVendorId => ({usbVendorId}))});
        if (!vendors.includes(port.getInfo().usbVendorId)) throw Error("Unexpected USB vendor.  Check the spare.");
        await port.open({baudRate:115200});
        opened = true;
        show("Reading the USB companion…");
        await new Promise(done => setTimeout(done, 450));
        client = new SpareReader(port);
        const dev = await client.query(Constants.ResponseCodes.DeviceInfo,
            () => client.sendCommandDeviceQuery(Constants.SupportedCompanionProtocolVersion));
        const info = await client.query(Constants.ResponseCodes.SelfInfo, () => client.sendCommandAppStart());
        value = inspect(dev, info);
    } catch (e) {
        problem = e.name === "NotFoundError" ? "Selection cancelled.  No changes made." :
            !opened ? "Unable to open the spare.  Close the flasher and serial monitors, then retry." :
            e.message;
    } finally {
        try {
            if (client) {
                try { await timeout(client.reader.cancel(),1500); } catch {}
                try { client.reader.releaseLock(); } catch {}
            }
            if (opened) await timeout(port.close(),2500);
        } catch { problem = "Could not confirm USB release.  Close this tab and reconnect the spare."; }
        button.disabled = false;
    }
    if (problem || !value) { show(problem || "No data returned.", "warn"); return; }
    snapshot = value;
    el("model").textContent = value.model;
    el("profile").textContent = value.radio;
    el("key").textContent = value.key;
    result.hidden = false;
    show("Identity read · USB released", "ok");
}
button.onclick = readSpare;
el("copy").onclick = async () => {
    if (!snapshot) return;
    try {
        await navigator.clipboard.writeText(snapshot.key);
        show("Public key copied.  No enrolment has been made.", "ok");
    } catch { show("Select and copy the public key manually.", "warn"); }
};
if (!navigator.serial?.requestPort) {
    button.disabled = true;
    show("Open the saved HTML file on a computer in Chrome or Edge with Web Serial enabled.", "warn");
}
