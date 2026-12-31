# SC-D70 sound device

**Goal:** make the SC-D70 a stereo input and output in Sound settings, for any Mac app.

**Status, 2026-12-30:** built in `audio-driver/`, installed on this Mac, and working through CoreAudio at
44.1 and 48 kHz.

## Decision: adapt the GT-10 driver

`audio-driver/` is adapted from
[boss-gt-10-driver-macos](https://github.com/lukasmalkmus/boss-gt-10-driver-macos) (MIT, commit
`85bc688`). Its `LICENSE` must stay with every copy. It uses Apple's older
IOUSBLib.

## Behaviour

- One device, "SC-D70": 2 in, 2 out, 24-bit, at the rate the unit is switched to.
- **Sample rate:** 44.1 or 48 kHz, read from the USB descriptor each time the unit appears, because the
  front-panel choice only takes effect at power-on. After a change the driver asks macOS to switch, and
  sends no audio until it has. Apps cannot change the rate.
- The device stays listed while the unit is off; apps then hear silence. Audio resumes when it is back.
- After a USB fault the stream restarts: three times at once, then every second while an app wants audio.
  Ten good seconds reset the count.
- No Mac volume control. USB AUDIO LEVEL and the unit's knobs set the level. In the middle that knob passes
  audio unchanged; at maximum it doubles it (127/64), so loud audio should clip.
- Latency reported to apps: 9.4 ms inside the unit (450 frames at 48 kHz, 414 at 44.1), plus safety
  margins of 48 ms in and 74 ms out, slightly more at 44.1 kHz. About 131 ms there and back at 48 kHz, before the app's own buffers. Fine for playback and
  recording, because apps compensate. Not for monitoring yourself through the Mac: use the unit's own
  headphone output for that.
- It configures the unit itself if nothing else has, so it does not depend on the bridge.

## Changes from the GT-10 driver

| Change | Why |
|---|---|
| USB IDs, names, endpoint checks, 312-byte packets | different unit |
| Rate read from the unit, macOS asked to change it | 44.1/48 kHz switch |
| Sample size read as 3 bytes when the descriptor says 2 | the unit's descriptor is wrong |
| Keeps restarting after faults | the original gives up after three |
| 64 ms USB queue each way, not 16; larger margins to match | see "Why the queue is 64 ms" |
| Logs the worst delay of each run | shows how much of the queue is really used |
| Reports the unit's own delay | the original reports none |

Kept as it was: the rule never to close an interface or leave altsetting 1 while transfers are pending.
Its author traced a kernel panic to that.

## Test results on the unit, 2026-12-30

At 48 kHz except where 44.1 is named.

`Tests/host_sim.c` loads the built plug-in and runs it as Apple's host would, on a real-time thread. It
plays faint noise (about -66 dBFS) and compares it with the unit's own recording, sample by sample.

| Queue | Test | Result |
|---|---|---|
| 16 ms (GT-10) | up to 60 s, idle and with all cores busy | exact with 512-frame buffers; some runs with 64-frame buffers lost a few ms |
| 16 ms | 64-frame buffers, 10 minutes | **failed:** two dropouts of about 0.3 s |
| 32 ms | 64-frame buffers, 20 minutes | **failed:** 22 dropouts |
| 64 ms (now) | frozen 20 times for 20 ms | exact |
| 64 ms | 64-frame buffers, 30 minutes, on-device AI started every minute | **exact**, 86,393,088 frames compared; rode through a 30 ms stall |
| 64 ms, **44.1 kHz** | both buffer sizes, 20 freezes of 20 ms, repeated starts | exact |
| 64 ms, **44.1 kHz** | 64-frame buffers, 30 minutes, on-device AI started every minute | **exact**, 79,372,160 frames compared; rode through a 28 ms stall |

### Installed, through CoreAudio

`Tests/hal_loopback.c` (`make hal-loopback`) uses the installed device as an app would. USB AUDIO LEVEL
was in the middle. macOS has to allow the program that starts it to use the microphone.

| Test at 44.1 kHz | Result |
|---|---|
| 512-frame buffers, 20 s | exact |
| 64, 128, 1024 and 4096-frame buffers, 15 s each | exact |
| eight starts, 3 s each, 256-frame buffers | exact |
| 64-frame buffers, 30 minutes, on-device AI started every minute, 6,800 MIDI queries through the bridge | **exact**, 79,944,768 frames compared, worst delay 28 ms, no overloads, every query answered |

| Test at 48 kHz | Result |
|---|---|
| 64, 512 and 1024-frame buffers, 20 s each, starting 8 s after power-on | exact, but see below |
| 512-frame buffers, first 39 minutes of a longer run | exact, about 112 million frames compared |

**Rate change.** The unit was switched off with the driver idle, set to 48 kHz, and switched on. The driver
released it, found it again and had macOS on the new rate 17 ms later, with nothing restarted. The MIDI
bridge reconnected too, so the two can share the unit at power-on.

**Power-off during playback.** At 48 kHz with 512-frame buffers, the owner switched the unit off for about
15 s. The driver stopped the stream, released the unit, found it again, set its configuration itself this
time, and was streaming 70 ms after finding it, with the app still running. The app heard silence
meanwhile and saw two jumps in the device's time. Once the pattern matched again, the remaining minute or so
were exact, and so was a fresh run. No crash, and the bridge reconnected.

**INST+WAVE has to be chosen again after power-on.** Both times the unit was switched on, the recording
matched only 13 to 14 s after it appeared on USB. The owner explains this: they wait for the unit's
power-on sequence to finish, then press the source button until it reaches INST+WAVE, the 4th of 7 or 8
modes. In the test during playback the recording switched between silence and faint other audio before it matched, which
fits stepping through the modes. How soon the unit passes audio by itself has not been measured.

**Mac sleep during playback.** At 48 kHz with 512-frame buffers, the owner put the Mac to sleep from the Apple
menu. macOS paused the app's audio, slept 4 s, half-woke for 31 s with the screen off, then slept 167 s. The driver
stopped and restarted its stream without a USB error each time. After the full wake the pattern matched again
within about a second and stayed exact for the remaining 75 s, through an 18 ms stall. A fresh run was
exact. The unit kept its mode, and MIDI still worked. Not tested: sleep on battery, or for hours.

**Another app's sound.** From 21:57:31 to 21:57:34 the 48 kHz run recorded loud audio that was not the test
pattern. macOS was playing a notification sound through the SC-D70 at exactly that time, mixed with the test.
The driver kept both going, and the pattern matched again afterwards at the same delay. The Mac's
usual output was missing from 21:45 to 22:02, and macOS falls back to the output chosen before it, here the
SC-D70. For clean test runs, keep another output chosen and connected.

Measured at 44.1 kHz from app to app, out through the unit and back: 145 ms with 64-frame buffers, 165 ms with 512,
328 ms with 4096. The unit answers a MIDI identity request with `F0 7E 10 06 02 41 42 00 00 07 02 00 00 00 F7`.

### Why the queue is 64 ms

macOS sometimes stops serving USB for a moment, on this Mac for 10 to over 30 ms, in clusters. A single
"queue this transfer" call was seen to block for 17 ms, while a real-time thread that does not use USB
was never late. In 15 of 16 stalls the kernel's Neural Engine driver was active in the log, and starting
Apple's on-device AI model caused stalls of 8 and 12 ms, with none in the runs before and after. A
driver cannot prevent this, only queue enough audio to ride through it.

Pinning 930 MB of memory, which loading a model also does, caused no stalls. Full CPU load caused none.

After a restart the delay was once 451 frames instead of 450. In the failed 20-minute run the comparison
also stayed wrong for about 200 s after a cluster of dropouts, until the next restart. The likely reason is
such a shift, which the test could not follow then; it can now. Not confirmed, and not seen since.

## Not tested

- A rate change while audio is playing, and unplugging.
- Recording in a real app. The owner has listened to music through it at 44.1 kHz: "Sounds good".

## Next steps

- [x] Repeat the tests with the unit set to 44.1 kHz, uninstalled. The driver found the rate by itself.
- [x] **Owner:** install. This asks for an admin password and interrupts all Mac audio for a few seconds.
  Turn the headphone volume down first.

```bash
make -C audio-driver driver-check
```

- [x] Check the device in `system_profiler SPAudioDataType`, then run the loopback through CoreAudio.
- [ ] **Owner:** record in a real app; unplug.
- [ ] A run of several hours.
- [ ] Later, if lower delay is wanted: Apple's `LowLatencyReadIsochPipeAsync` calls share the buffers with
  the kernel, so audio could be read and written closer to the wire while the queue stays long.

To remove it:

```bash
make -C audio-driver driver-uninstall
```

## What is already known

Measured on this Mac on 2026-12-30 with the unit in INST+WAVE and USB AUDIO LEVEL in the middle,
as the owner later reported. An earlier version of this file said maximum.

| Question | Finding |
|---|---|
| Sample format | 24-bit little-endian, 3 bytes, stereo, 48 kHz, both directions |
| Is playback exact? | Yes. Playback comes back in the recording, and every sample matched |
| Delay inside the unit | 450 frames (9.4 ms) from USB playback to USB recording |
| Smallest clean queue, normal thread priority | 40 ms (10 ms x 4), also with all cores busy; 20 s runs. 30 ms failed even when idle |
| Unit's clock | About 3 parts per million slower than the Mac's; see "Long runs" |
| Plug-in architecture | Plain `arm64` works: Microsoft's plug-in runs natively in Apple's host. No `arm64e`, no boot setting |
| Signing | No Apple certificate is needed when you build it yourself: signed ad hoc, the installed driver loads on macOS 27.3. Apple's host refuses *invalid* signatures |
| USB from inside the host | Works through Apple's older IOUSBLib, as the installed driver shows. The newer IOUSBHost was not tried there |

### Long runs

Two 10-minute runs, 60 ms queue, both directions at once, every sample checked:

| Playback packets | USB errors | Glitches | Unit's clock by the Mac's |
|---|---|---|---|
| follow the unit's recording packets | 0 of 1,200,000 | 0 | 47,999.85 Hz |
| always 48 frames | 0 of 1,200,000 | 0 | 47,999.83 Hz |

The unit runs about 3 parts per million slow. Over 10 minutes the fixed-rate run sent only about 55
frames more than the unit consumed, and nothing broke, so following the clock is **not proven
necessary** by this test. It is still the design, because the surplus must eventually overflow the
unit's buffer (size unknown), and it costs nothing.

## MIDI later: a CoreMIDI plug-in

Worth doing after audio. Apple's MIDI server would load it, so no login item is needed, and the unit
would show as a real device in Audio MIDI Setup. All ports can be offered: Synth A, Synth B, MIDI In
and MIDI Out. Write it from Apple's `MIDIDriver.h` and our own code.
Do audio first, because today the bridge is what configures the unit.
