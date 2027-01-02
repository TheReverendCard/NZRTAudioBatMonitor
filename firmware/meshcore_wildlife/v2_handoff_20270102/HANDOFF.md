# V2 firmware handoff snapshot

This is a snapshot of the separate GUARD7T candidate prepared by another agent. The source ZIP SHA-256 was `c90eacff2692d21714a2ae20b1130fa55a7eeb7f1f90fd5ba6cced2287b2ec6e` when copied. The other agent may update that candidate; check with its active development thread before treating this snapshot as current.

The package's README describes selective upload, independent MeshCore notification decisions, retrospective replay and desktop tests. At the time of this snapshot the package stated that an ESP32 build, device tests and R1 enrolment remained outstanding. A later build attempt in the other thread was reported unsuccessful; no device upload was reported there. Do not infer deployment or field performance from this snapshot.

The separate `V2-next-shadow` prototype in this workspace is an experimental GUARD6 shadow-only overlay. It is not GUARD7T and does not implement its selective upload or live notifications. Its own README records its host checks, sample parity tests and local ESP32 build. It has not been flashed or tested on hardware.

Private device settings, firmware images, credentials, build directories and recordings are excluded from the GitHub handoff. Source material in `V2-GUARD7T` and selected `V2-next-shadow` files are provided for review and coordination only.
