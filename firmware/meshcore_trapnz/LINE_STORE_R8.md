# Shared event store for r8 bench tests

**31 December 2026.**  [LineStore.h](LineStore.h) now uses LNS2.  This supersedes the LNS1 figures in [SCALE.md](SCALE.md).  The installed r7 store, its NVS layout and authenticated administration remain separate.  These are host tests of the storage algorithm.  The tests cannot establish a safe flash capacity, solar endurance, sustained upload rate or a supported number of radios.

## Integration rules

- Call the store under one lock.  Authenticate the complete MeshCore key before invoking it.  The RAM hash only selects candidates.  Authorise management commands separately.  Use an explicit role for each new binding.  Trap accepts Set, Sprung, Vibration and Heartbeat.  Acoustic accepts BA1 and a heartbeat without trap state.  Tank reserves the key and station ID for the separate fresh reading handler.  The durable alarm store refuses tank records and bait values.
- Read bindings with `lookup(key,out)` or `describe(index,out)`.  Check the return value before using the result.  A paused station still resolves.  Pause closes intake and preserves its queued deliveries.  A replacement needs a distinct key and deployment ID.  Paused bindings still occupy space.  These immutable bindings prevent reassignment of history.  Reclamation or reusing an existing physical key in a different deployment needs a separate migration.
- The optional `enrol(key,id,role,drained)` imports a validated, empty r7 journal.  Check the role independently and reconcile all pending r7 records before calling it.  The import retains high sequence, state, time and the known 64 replay bits.  Sequences r7 already aged out stay closed.  It cannot reconstruct missing history.  Keep the r7 backup and verify the new bindings before any cutover.  LNS2 refuses to mount LNS1.
- Allocate consecutive, persistent sequences starting at one per new deployment.  BA1 and TN1 share that sequence.  Keep unsent records at source and reuse each original ID and body.  `through` is the highest contiguous or previously closed sequence.  Up to 512 later IDs may arrive out of order, including after restart.  A larger gap returns `gap` without advancing the window.  Send missing IDs first.  Reconcile an irrecoverable hole explicitly.  Never wrap a 32-bit sequence back to one.
- A lower sequence or backwards clock is accepted as historical, with the original timestamp and `Delivery.late`.  It cannot move the local last known trap state or time backwards.  The flag is local metadata.  A receiver still needs its own stale-state checks.  The code does not infer accurate UTC from a bad clock.
- `ok` from ingest requires storage commit and readback.  `duplicate` requires an exact retained payload match, either pending or most recently confirmed.  Changed retained content returns `conflict`.  A replay without payload proof returns `old` and needs receiver reconciliation before any positive acknowledgement.  A MeshCore transport reply alone proves none of these conditions.  Quota, reserve and full results leave the rejected record with the sender.
- Rotate upload attempts with `poll(delivery,eligible)` where the predicate receives the station index.  Hold the lock only while polling and confirming.  A skipped or blocked head retains its place.  The uploader owns per-station backoff.  Confirm against the same retained event and exact receiver receipt.  An empty poll can mean that all queued heads are blocked.  Check `queued()` separately.

## Storage contract

Provide an exclusive range of `Store::bytes` bytes, initially all 0xff, with ordered, durable writes on success.  The publication byte at offset 16 must change atomically even on error.  A failed larger write may tear within its own range.  The store writes and reads back a checksummed redo, publishes it, writes and verifies the records, then clears the marker.  It stops on I/O uncertainty.  Remount and reconcile the same operation before proceeding.  A failed mount must never trigger formatting.  Readback alone cannot prove a filesystem has flushed its caches.  Verify the adapter's durability, isolation, write latency and wear under physical power cuts before use.

### ESP32 adapter with init=3

The 235,238-byte store is followed by two alternating 16-byte progress tags.  Each has a random 64-bit generation, a 32-bit step and a 32-bit running check over the redo contents.  The adapter keeps a corresponding 16-byte record in NVS (`line8redo`).  An even step names a completed file tag.  An odd step keeps the previous file tag and identifies the one redo allowed to finish.  Verify the saved progress and the redo before replay.  Write and read back the other tag before publishing the completed step in NVS.  Refuse exhausted counters.  A published store must also preserve the original imported trial, owner, role, deployment ID and replay history.  Pause, normal gap filling and changes to the receiver or CA remain possible.

The previous format is incompatible.  Never mix a file and NVS from separate backups.  These checks detect accidental mismatches in the tested cases.  They cannot detect a coordinated rollback or guarantee durable writes.  The two tags can occupy the same flash page.  One additional tag write and two NVS updates per transaction require real wear, power-loss and latency tests.  Preserve the paired records for diagnosis on any fault.

Media bytes equal 230 plus 182 per configured station and 23 per configured event.  The RAM index uses 8 bytes per station and 2 per event plus fixed object overhead.  Budget buffers, lock contention, retries, network tasks, the filesystem and free space separately.  LNS2 uses 16-bit slot indices.  Each configured count has a maximum of 65,534.  Duplicate checks can scan a single sender's pending records.

## Repeatable checks

Build and run [test_site.cpp](test_site.cpp) as in the repository workflow.  [test_line_store.h](test_line_store.h) uses only simulated media.  The Windows x64 MSVC run exercised the following workloads with four heartbeats per day and one alarm per station.

| Stations | Days | Records | Media bytes | Host object bytes |
|---:|---:|---:|---:|---:|
| 4 | 1 | 20 | 1,418 | 104 |
| 32 | 7 | 928 | 27,398 | 2,144 |
| 100 | 7 | 2,900 | 85,130 | 6,632 |
| 250 | 7 | 7,250 | 212,480 | 16,528 |
| 500 | 7 | 14,500 | 424,730 | 33,032 |
| 1,000 | 7 | 29,000 | 849,230 | 66,032 |
| 500 | 30 | 60,500 | 1,482,730 | 125,032 |

The separate 256-station, 8,192-event example uses 235,238 media bytes.  One synthetic source attempts 6,283 acoustic IDs in sequence.  At each of three quota refusals it retains the refused event, admits a trap alarm while 2,048 acoustic events are waiting, confirms the alarm, drains the backlog and retries the refused ID unchanged.  The test checks all 6,283 deliveries and three alarms.  This workload does not model on-air traffic or prove the gateway can hold all 6,283 records from one station simultaneously.

Other checks cover 47 injected write failures including interrupted replay, silently skipped writes and pause changes.  They cover corruption, full storage, colliding sender prefixes, role rejection, changed retries, a changed delivery during confirmation, seeded r7 gaps, sequence 66 followed by 1 and 2, a one-second backwards correction, the 513th outstanding offset, four full bitmap cycles and the final 32-bit sequence.

### Mixed profile

Build [test_r8.cpp](test_r8.cpp) separately using the same host compiler.  The MSVC run registered 200 trap stations, 54 acoustic stations and two gauges with the same first key byte.  Seven days of four check-ins per day per non-gauge station produced 7,112 health records.  Two 15-minute tank streams each replaced 672 measurements outside the alarm queue.  A burst of 1,079 acoustic records and one Sprung filled the remaining slots.  Routine traffic was refused in the reserve and the next alarm was refused at capacity.  After remounting, the test temporarily blocked one station, refused a conflicting receipt, remounted again mid-drain and reconciled all 8,192 original IDs.  It then admitted the refused alarm and tested the 2,048-record individual quota.  These are synthetic host identities and mock receipts.

The same executable checks tank parser bounds, boot changes, stale reports, direct routing, expiry across the millisecond rollover, cold-clock timestamp reconstruction, probe fault versus empty water level, exact receipts, capped retry timing, health configuration, battery hysteresis and batching delays.  The tests exercise [R8Types.h](R8Types.h) in isolation.  They do not run the actual radio, file adapter, scheduler, network or battery controller.
