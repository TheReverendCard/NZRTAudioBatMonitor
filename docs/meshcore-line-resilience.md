# Keeping observations on remote monitor lines

**31 December 2026 · design priorities for [trap and bait lines](TRAPNZ_MESHCORE.md), [acoustic stations](../firmware/meshcore_trapnz/BAT_ACTIVITY.md) and the [gateway](../firmware/meshcore_trapnz/SCALE.md).**  The host tests cover heartbeat spans and overlapping wake windows.  Persistent relay handoffs, daily summaries and battery bands still need implementation and field validation.

## Pass a message across different wake periods

The [stock MeshCore repeater](https://github.com/meshcore-dev/MeshCore/blob/a2921870ce519bc05db29e1a8aa6d717ba19624c/src/Dispatcher.cpp#L108-L124) releases a packet after sending or timing out.  Use ordinary forwarding where the route is awake.  On an isolated branch, selected monitors could accept responsibility for a message and retain it across restarts until the next neighbour wakes.

1. **Record at source.**  Persist the original sensor identity, deployment generation, sequence, capture time and clock quality with the observation.  Preserve the identity and contents on retry.  Acoustic notifications carry no audio.  Keep WAV recording and transfer independent.
2. **Choose trusted relays explicitly.**  Ordinary repeaters cannot inspect a private message addressed to the gateway.  Use a versioned handoff between authorised neighbours with the original observation authenticated and confidential through to the gateway.  Keep relay permissions separate from administration.  Bound hop count, suppress loops and reject conflicting copies.
3. **Confirm storage at each handoff.**  Commit and verify the incoming record before returning an authenticated receipt for that exact item and next custodian.  Only then may the previous holder release its queued copy.  On missing receipt, retry the same item.  A matching duplicate earns the same receipt without another insertion.  A full or faulty relay must decline custody visibly.  Track gateway storage, receiver commit and provider acceptance separately.  The [r6 HTTPS receipt](../firmware/meshcore_trapnz/FIELD.md) covers only the receiver commit.
4. **Budget for the whole branch.**  Adjacent neighbours need overlapping time for wake-up, transmission and receipt.  A relay can sleep between receiving and forwarding.  Include its listening, clock drift, retries and downstream work in the energy budget.  Keep the event pending at cutoff.  Report oldest pending age and overdue contacts.  A missed window can add an entire cycle per hop.  Use more frequent windows or an always-listening path where that exceeds the alarm deadline.

## Reduce routine detail before storage runs out

Only the source or authorised destination can summarise healthy observations.  Preserve records already accepted for handoff or in flight.  Select thresholds from measured free bytes, queue growth, worst outage, write overhead and alarm reserve.  Require sustained recovery before restoring finer detail.

| Pressure | Proposed retention for routine check-ins |
|---|---|
| Normal | Exact observations or [reversible spans](../firmware/meshcore_trapnz/LinePolicy.h) |
| Rising | First and last times, actual count, voltage range and last reading |
| High | Separate UTC-day summaries with observed count, gaps and battery band |
| Critical | Last confirmed health and contact time per device, missed contacts and explicit counts of lost detail |

Calibrate **High, Medium, Low and Danger** under load for each battery chemistry and board.  Use hysteresis to prevent rapid switching.  Missing voltage stays unknown.  Preserve exact times for threshold crossings, low battery, faults, recovery, trap transitions, vibration, bait readings and acoustic detections.  End a span at any gap, clock uncertainty, identity change or exception.  Never infer continuous health from isolated samples.

Require explicit consent for lossy retention, a versioned summary format and matching durable receipt.  Commit the replacement safely before reclaiming raw space.  Never invent individual Trap.NZ records from a daily summary.

**Bench acceptance.**  Interrupt power on either side of a handoff or compaction.  Drop receipts, change routes, miss a relay window, fill a queue and cross a day boundary with an alarm.  Reconcile original identities, exact alerts, summary counts, duplicates, latency and energy use before field deployment.
