# 2026-12-29: OTD MeshCore Bench 01

Status: local bench candidate only, not deployed. The live Open Transit Display gateway continues to use the existing 915 MHz profile and is not interrupted. V3 is unchanged and remains MeshCore receive-only.

The existing SX1262 bus gateway is the test transmitter; no second MeshCore device purchase is necessary. The candidate extends the OTD 0.8.5 USB bridge from the 0.8.5.1 installed gateway package. `OTD?` reports `mesh_test=1` while preserving `mesh_tx=0` (no general mesh traffic). The explicit serial command `MESH TEST <current UTC epoch seconds>` produces one signed, direct zero-hop MeshCore sensor advert named OTD Bench, no location, ephemeral per-boot identity, 15-second cooldown. It switches to 917.375 MHz, BW62.5 kHz, SF7, CR4/5, sync 0x12, preamble 16, 10 dBm, then restores OTD at 915 MHz / 125 kHz / SF9 / CR4/7 / sync 0x12 / preamble 8 / 10 dBm, even on test failure; failed restores retry every five seconds and normal TX is blocked until ready.

Desk validation: the actual Ed25519 signature verifies, a changed signature message is rejected, V3's parser counts the advert as direct/zero-hop, and the mocked restore sequence runs on setup or TX failure. Local ESP32 Arduino 4.0.0 CLI build could not complete because Xtensa failed to launch (Illegal System DLL Relocation); compile and bench RF validation remain mandatory.

Procedure: stop the OTD host during a suitable maintenance window, verify and upload only to the identified gateway, test `OTD?`, start V3 `mesh on`, send the command from the gateway serial console, and check `profile_rc=0 tx_attempt=1 tx_rc=0 restore_rc=0 radio_ready=1` plus increases in V3 rx and adv, last_type=4, hops=0, RSSI/SNR. Repeat during V3 `fulltest` and audio capture; then `mesh off`, restore/restart OTD host, verify normal bus traffic or roll back. Full local package OTD-MeshCore-Bench01 includes the sketch, signed advert implementation, open-source Ed25519 subset and host tests. No detection transmission, gateway acknowledgements or relaying yet.

## Revision 02 supersedes revision 01

The installed RadioLib 8.0.0 SX126x API uses `setDio1Action` and `clearDio1Action`. Revision 02 replaces all five obsolete packet-received callback calls across normal OTD and test paths; `OTD?` adds `bench_rev=2`. The frequency profiles, signing, restore, and rate limiting are unchanged. Host tests passed again; actual whole-sketch IDE build and RF transmission are still unverified. Use OTD-MeshCore-Bench02 instead of Bench01; live OTD and V3 remain unchanged.
