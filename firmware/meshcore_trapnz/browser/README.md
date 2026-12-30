# Receiver setup in a browser

**Preferred for changing an existing D5-01-r5, r6 or r7 receiver.  Experimental.**  The browser connects to the Bluetooth companion.  That companion sends authenticated private commands to the gateway over LoRa.  First provisioning, Wi-Fi credentials and sensor enrolment still use trusted USB as described in [FIELD.md](../FIELD.md).  Routine restarts and compatible firmware updates keep the saved endpoint.  Do not repeat a completed migration to test this page.

The phone command sequence has been used on r5.  The browser workflow has software tests with simulated Bluetooth.  A real companion and gateway still need validation.  Start with a read-only status request.  Keep the manual [phone procedure](../FIELD.md#change-the-receiver-address-port-or-certificate-from-the-app) available.

## Build the page once

From a trusted checkout of this branch, enter `firmware/meshcore_trapnz/browser` and use Python 3.10 or newer.

```sh
python build.py
```

This creates `Receiver-Setup.html` without overwriting an existing file.  The build downloads [MeshCore.js 1.15.1](https://github.com/meshcore-dev/meshcore.js/tree/af77cb02e7e089ec0ac9258a069a8fa2457b2255) from the upstream repository and checks each included module against its pinned SHA-256.  For an offline build supply `--source PATH_TO_MESHCORE_JS` pointing to that revision.  No npm install or external service is needed at runtime.  The output includes the upstream MIT notice.  Keep the page local.  Use a trusted build when entering credentials.

Open the generated file in a Web Bluetooth capable desktop browser, such as Chrome or Edge.  If your browser disables BLE for local files, put **only that HTML file** in a new empty directory, run `python -m http.server 8765 --bind 127.0.0.1` from that directory, visit `http://127.0.0.1:8765/Receiver-Setup.html` and stop the server with Ctrl+C afterwards.  Never serve a receiver data directory or a project directory containing private settings.

## Walkthrough

1. **Connect the companion.**  First read waiting messages in the normal client, disconnect that client, and make the companion available for setup.  The companion has a single inbox.  Fetching a reply also consumes any preceding messages.  The page displays unrelated messages for this session only.  Save anything important before closing.  Choose the same Bluetooth companion used for administration, for example a XIAO with BLE companion firmware.  Leave the gateway running.
2. **Select the gateway.**  Choose an existing repeater contact and compare its full public key against your trusted installation record.  Contacts with ambiguous six-byte prefixes are excluded.  Stop on any mismatch.  Use an existing administrator session or enter the gateway's individual administrator password locally.  Use **Check access and read status**.  Confirm the correct revision, existing destination and an empty queue.  Stop here for a read-only check.  The page never changes the access list.
3. **Choose the public plan.**  Follow the [receiver change procedure](../FIELD.md#change-the-receiver-address-port-or-certificate-from-the-app) to back up, prepare and start the intended receiver.  Keep its ingest token and complete history.  Generate the standard `--admin-plan` with the matching provisioning tool.  Save its public stdout in UTF-8 or paste just the lines from `rx begin` to `rx status`.  Select the file or paste the text, then choose **Test receiver**.  Compare the address and fingerprint against the receiver console before accepting.  The page parses the expected fields and reconstructs the commands.  It does not execute an arbitrary script.  Never provide a token, private key or Wi-Fi settings in the plan.
4. **Review and save.**  The gateway pauses delivery during the ten-minute proposal.  The page waits for each reply, retries an identical certificate line once on timeout, and skips uploading the CA if it matches the existing fingerprint.  It asks the gateway to challenge the proposed HTTPS listener.  Compare the verified destination and fingerprint with the console again.  Explicitly approve **Apply and check**.  The page rechecks the candidate, empty queue and one-time confirmation, saves once, and requests a fresh active check.  Require the new endpoint and `check=200`.  Confirm the same after a controlled restart.  Retain the rollback copy.

If the gateway has pending records the page stops.  It never sends `rx move`.  If the reply is lost after a save, read status before doing anything else.  Do not blindly retry.  Abandon an unsaved change with **Cancel proposal** when available or use the original administrator session and `rx cancel` once a probe has finished.  The gateway also expires the proposal.  If the companion disconnects, reconnect and inspect status before restarting.  The page does not store passwords, plans or approval codes across page loads.

The [official web app](https://app.meshcore.nz/) is a separate general client.  This project's setup page uses the same companion and upstream library.  Use one client at a time.

## Reproducible checks

Use Node 22 or newer after building the page.

```sh
node --test test.mjs
node smoke.mjs Receiver-Setup.html
```

The first suite verifies r5, r6 and r7 status parsing, refuses unknown revisions before staging and exercises reply matching, lost acknowledgements, changed destinations, expiry, queue guards and a missing save reply.  The second drives the generated page through the real MeshCore.js frame encoder and decoder with simulated browser controls and Bluetooth.  Neither test pairs with a radio.  Before recommending unattended use, validate the browser, companion and r5/r6/r7 gateway together on a bench, including a dropped reply and a cancelled change.

## Check a spare XIAO over USB

This is a separate, read-only bench tool.  It uses the same pinned [MeshCore.js](https://github.com/meshcore-dev/meshcore.js/tree/af77cb02e7e089ec0ac9258a069a8fa2457b2255) release and its Web Serial transport.  It needs neither gateway credentials nor a site configuration.

```sh
python build.py --spare
node smoke-spare.mjs Spare-XIAO.html
```

1. Use a dedicated XIAO ESP32-S3 with the Wio-SX1262 add-on and a matching antenna attached before powering it.  Keep the administrator companion separate.  Identify the spare's own USB port.  Preserve any contents you need before changing firmware.
2. For a new installation use [MeshCore Flasher](https://flasher.meshcore.io/) and select **Seeed Studio Xiao S3 WIO**, then **Companion USB**.  A full erase removes the old identity.  Never erase an enrolled radio for this check.  Close the flasher after installation.
3. Open the saved `Spare-XIAO.html` in desktop Chrome or Edge.  Choose **Read spare radio**, then the USB port for the spare.  Check the reported model, compare the radio settings to the intended gateway, and retain the public key locally.  Sender and gateway identities must differ.  If the port is unavailable, close other serial clients first.
4. The page only queries DeviceInfo and SelfInfo and then closes its port.  It does not request adverts, set radio parameters, grant permissions or send a test event.  An appropriate reported model does not establish working RF.  The source is tested with simulated serial frames.  Physical checks are still required.

Before enrolling, choose a durable sensor identity.  The r6 configuration can append bindings, up to four, and cannot replace or delete one in normal setup.  Reserve a permanent test slot only if you plan to keep it.  For an r7 bench trial, use the separate trial instructions in the field guide.  The receiver setup page leaves enrolment unchanged.  Follow [FIELD.md](../FIELD.md) and [BAT_ACTIVITY.md](../BAT_ACTIVITY.md) for enrolment and receiver allowlisting.  Use a distinct test ID and isolate it from research data.  Verify actual receiver storage and publication independently of the sender's local send result.

## Optional New Zealand narrow setup for a new spare

Use only for the specific bench transition from a newly flashed Xiao S3 WIO reporting 869.618 MHz, 62.5 kHz, SF8 and 4/5 to a gateway using **917.375 MHz, 62.5 kHz, SF7 and 4/5**.  Verify the intended network and equipment before applying.  For a different profile use your usual companion configuration tool.

```sh
python build.py --nz
node smoke-nz.mjs XIAO-NZ.html
```

Close other serial clients and open `XIAO-NZ.html`.  Attach the LoRa antenna, select **Read spare radio**, and choose the spare's USB port.  Confirm the current and proposed settings, model and public key before pressing **Apply NZ Narrow to this spare**.  The page reopens the same port and checks identity and parameters before issuing a single MeshCore radio profile command.  It refuses an unexpected profile and an enabled or unknown client repeat state because the radio command can clear that setting.  It checks the key, transmit power and new profile on read-back.  This does not enrol a peer or request any LoRa transmission.

If verification fails, use **Read spare radio** again before making any decision.  For a persistence check, power cycle the spare and read it again.  Keep the original read-only page for other inspections.  The simulations exercise a switched radio, repeat enabled, repeated clicks, stale read-back and an already configured radio.
