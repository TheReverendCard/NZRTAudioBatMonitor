# nRF52840 companion: routed duplicate chat messages

**2 January 2027 field observation:** the phone showed two copies of the same message, one 2-hop and one 3-hop. The exact phone app version, radio firmware version, payload class, timing and packet hashes are not yet recorded. Do not assume this was a repeater malfunction or that the two packets had identical payloads.

## Upstream behaviour

The [1.19.0 packet hash](https://github.com/meshcore-dev/MeshCore/blob/companion-v1.19.0/src/Packet.cpp) excludes the mutable route for normal text packets (TRACE is an exception). [SimpleMeshTables](https://github.com/meshcore-dev/MeshCore/blob/companion-v1.19.0/src/helpers/SimpleMeshTables.h) holds 160 packet hashes across all traffic, so unrelated traffic can evict a packet before a delayed copy arrives. [Issue #3199](https://github.com/meshcore-dev/MeshCore/issues/3199) describes this as a possible cause of duplicate notifications. The December 1.19.0 release notes do not establish that this symptom has been fixed. The current locally deployed nRF build has not been identified. Our gateway's sensor-sequence deduplication is independent and does not protect stock phone-companion chat.

## Candidate

`prepare.py` applies an opt-in overlay to exact upstream companion-v1.19.0 source blobs. It keeps the existing radio cache, forwarding, ACKs and raw packet logs untouched. Plain direct and channel text are checked by upstream's route-neutral 64-bit packet hash before entering the companion delivery queue or generating its message-waiting push. The full encrypted packet payload (which includes sender/channel and timestamp information) is hashed, so a subsequent independent transmission with a different payload isn't rejected merely because its visible text matches.

Pending queue frames retain the key until retrieved, replaced or dropped. Once dequeued, a separate 256-entry/10-minute recent-text cache suppresses late copies even after routing-cache rollover. A full queue that rejects a new item does not mark it delivered; eviction of an unread channel entry removes its pending key. This preserves the existing queue admission/priority semantics and avoids falsely recording an unqueued message as delivered. The stock queue's dequeue is not a durable phone acknowledgement. The cache is volatile and bounded; resets, extreme traffic, changed ciphertext/retransmissions and app-side notification bugs are not solved by this overlay. No changes to packet format, route choice, raw diagnostic logs, provider records or R1.

## Verification and build

```sh
python firmware/meshcore_trapnz/companion_dedup/prepare.py --self-test
git clone --branch companion-v1.19.0 --depth 1 https://github.com/meshcore-dev/MeshCore.git /tmp/meshcore-companion
python firmware/meshcore_trapnz/companion_dedup/prepare.py /tmp/meshcore-companion --check
python firmware/meshcore_trapnz/companion_dedup/prepare.py /tmp/meshcore-companion
pio run -d /tmp/meshcore-companion -e Xiao_nrf52_companion_radio_ble
```

The separate CI workflow runs the portable cache tests and builds the exact nRF52840 BLE companion. A passing compile is not proof of RF behaviour. Do not erase or flash the deployed radio until field validation is planned. Record firmware/app versions and a redacted receive log, then test on a spare or bench in BLE mode: a single message via two paths (2 then 3 hops), after more than 160 unrelated hashes, channel and plain DM, a genuinely new identical-text message, queue pressure/eviction, disconnected phone then reconnect, ACK recovery, and raw route visibility. Include a 10-minute-window/256-entry limit test and verify memory headroom. For duplicates after this overlay, compare packet hashes and application frames to distinguish changed retransmission from a duplicate phone notification. No blanket text-only filtering.

This branch is a candidate; current field deployment and shared repeater firmware are unchanged.
