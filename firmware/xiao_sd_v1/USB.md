# V1 1.0.17 USB microphone and SD recovery

Use an ESP32-S3 XIAO with Espressif Arduino 4.0.0, OPI PSRAM, USB-OTG (TinyUSB), and CDC, MSC and DFU **disabled on boot**.  On this board the CLI options are `USBMode=default,CDCOnBoot=cdc,MSCOnBoot=default,DFUOnBoot=default`.  Normal setup starts the management serial port and microphone together.  The alternate auto-CDC build starts serial and audio but cannot export the card.  A hardware-CDC build has serial only.

## Live microphone

Open the host recording application and select mono PCM16 at 192,000 samples/s.  A data cable and a USB host are required for streaming.  A power-only connection cannot receive samples.  Use a known ultrasonic source to check the host's actual capture bandwidth.  An application can silently resample the device.

The recorder supplies wideband PCM.  The sender copies blocks of up to 512 samples into an eight-block queue.  A full queue drops input instead of blocking acquisition.  At full rate, the queue holds about 21 ms.  Receiver activity, SD saving and microphone restarts can interrupt input.  This transport cannot fill capture gaps.

During a dedicated daytime microphone test send `s` twice, several seconds apart.  Read the two `V1_USB` lines.  Expect `ready=1`, `active=1`, and approximately 384,000 additional bytes per second.  `bytes` counts bytes accepted by the USB driver.  `queue_lost_input` counts samples dropped by a full queue.  `retired_bytes` counts queued data discarded after a stream-state change.  All counters wrap at 32 bits.  Check capture errors and the host recording separately.

## Read-only card recovery

On a trusted computer, close the microphone stream and send the exact command `!export` followed by Enter on the management console while the recorder is idle.  This exposes **the entire raw card**, including any private files.  A successful request restarts V1 once into an exclusive mass-storage session.  The recorder and its filesystem remain offline while the host has access.  The device reports write protection and rejects writes.  Eject the disk to restore the recorder.  A USB stop event or the five-minute limit also ends the session, so copy one small batch at a time.  An interrupted host copy can be incomplete.  A failed card or USB initialisation returns to normal startup.  The request survives only a software restart and is consumed before opening the card.

## Verification and source

Run `python -B test_usb.py` with a C++17 compiler (MSVC developer shell on Windows).  The test substitutes a simulated host, task queue and sector reader around the production glue headers.  Verify enumeration, sustained throughput, card access and restart on the board before field use.  Use a spare card with a known small WAV.  Compare copied contents, confirm the host reports read-only access, eject and confirm the serial port and microphone return.

`V1USB.h` and `V1SDExport.h` adapt this project's V3-DaySleep-01 microphone and one-shot recovery implementation.  The three local `USBAudioCard` files retain the V3 fixed-rate, mono 192 kHz changes to Espressif's Arduino USB audio driver.  They remain under [Apache 2.0](USB-APACHE-2.0.txt).  Keep the local files with the sketch.  No global USB driver edits are needed.
