# Roland SC-D70 USB activation: findings

Updated 2026-12-31, after installing the MIDI plug-in.
Source: the Linux 7.3.11 kernel tree, source files unmodified.
Host: macOS 27.3 (26C62), arm64, SC-D70 attached.

**Status: MIDI and basic audio both work from macOS, in both directions.** MIDI is usable by any
Mac app through the plug-in in `midi-plugin/`, installed on 2026-12-31 in place of the older
`sc-d70-bridge`. An audio driver is built,
is installed, and passes its tests through CoreAudio at 44.1 and 48 kHz, so the SC-D70 is now a Mac sound device. Nothing has been compared with a USB capture.

Labels: **[source]** read in the kernel tree, **[observed]** read from the device or this
Mac, **[inferred]** a conclusion that still needs checking.

## Main result

- Linux sends no SC-D70-specific or vendor-specific wake-up request. **[source]**
- macOS leaves the device unconfigured, so it shows no interfaces. **[observed]**
- Sending `SET_CONFIGURATION(1)` made all three interfaces appear, and they stayed after the
  tool exited. No root, entitlement or security change was needed. **[observed]**
- No Apple audio or MIDI driver bound to them, as expected for vendor-class interfaces.
  Custom user-space code is needed. **[observed]**
- With no other activation request sent, a note sent to Part A played and was confirmed by
  ear. **[observed]**
- The unit had been connected only to this Mac since before it was turned on (reported by its
  owner), so no other computer had set it up. `SET_CONFIGURATION(1)` alone is enough for MIDI
  output to Part A. **[observed]**

## The device

Full dump, taken before configuring: `sc-d70-descriptors.txt`. All values in this section
are **[observed]** unless marked.

`0582:000c`, full speed, device class `FF/00/FF`, self-powered, no strings, one
configuration (value 1) with three interfaces:

| Interface | Altsetting | Class | Endpoint |
|---|---|---|---|
| 0, playback | 0 | `FF/02/00` | none (idle) |
| | 1 | `FF/02/00` | `0x01` OUT, isochronous, 312 bytes, every 1 ms |
| 1, capture | 0 | `FF/02/00` | none (idle) |
| | 1 | `FF/02/00` | `0x81` IN, isochronous, 312 bytes, every 1 ms |
| 2, MIDI | 0 | `FF/FF/00` | `0x02` OUT bulk 32, `0x82` IN **bulk** 32 |
| | 1 | `FF/FF/00` | `0x02` OUT bulk 32, `0x82` IN **interrupt** 32, every 1 ms |

- Audio is stereo, 24-bit, in both directions. At the current setting only 48 kHz is
  advertised. A front-panel switch selects 44.1 or 48 kHz and takes effect at the next power-on (from the
  owner; read from the unit at both settings: at 44.1 kHz only the rate and the packet size, 288 bytes instead
  of 312, differ).
- There is no AudioControl interface and there are no MIDI jack descriptors.
- The audio endpoints advertise neither rate control nor pitch control.
- The format descriptor says 2 bytes per sample, which cannot hold 24 bits. The packet size
  fits 3: 312 bytes is exactly 52 stereo frames of 6 bytes, and 48 kHz needs 48 frames per
  ms. **[inferred]** Linux applies the same correction (`sound/usb/format.c:99-104`).

**Why macOS leaves it unconfigured [inferred]:** `AppleUSBHostCompositeDevice` matches device
classes 0, 7 and 239/2/1 only. The SC-D70 is class 255. No driver plist searched on this Mac
names vendor ID `0x0582`.

## What Linux should send to this device

Derived by applying the source to the real descriptors. Paths are relative to the kernel
tree; `stream.c`, `quirks.c`, `midi.c`, `implicit.c`, `clock.c`, `pcm.c`, `endpoint.c` and
`card.c` are in `sound/usb/`.

| # | When | Request | Setup bytes | Where |
|---|---|---|---|---|
| 1 | attach | **`SET_CONFIGURATION(1)`** | `00 09 01 00 00 00 00 00` | `drivers/usb/core/generic.c:248`, `drivers/usb/core/message.c:2216` |
| 2 | probe | `SET_INTERFACE(0, alt 0)` | `01 0b 00 00 00 00 00 00` | `stream.c:1261` |
| 3 | probe | `SET_INTERFACE(0, alt 1)` | `01 0b 01 00 00 00 00 00` | `stream.c:1263` |
| 4 | probe | `SET_INTERFACE(0, alt 0)` | as 2 | `quirks.c:111` |
| 5 | probe | `SET_INTERFACE(1, alt 0)` | `01 0b 00 00 01 00 00 00` | `stream.c:1261` |
| 6 | probe | `SET_INTERFACE(1, alt 1)` | `01 0b 01 00 01 00 00 00` | `stream.c:1263` |
| 7 | probe | `SET_INTERFACE(1, alt 0)` | as 5 | `quirks.c:111` |
| 8 | probe | `SET_INTERFACE(2, alt 1)` | `01 0b 01 00 02 00 00 00` | `midi.c:2118-2143` |

Descriptor reads happen before step 1. Steps 2-7 leave audio idle, so they look like generic
driver housekeeping rather than activation. **[inferred]** Step 8 selects interrupt MIDI input.
Only step 1 has been sent from macOS.

- **No rate or pitch requests**, because the endpoints do not advertise those controls
  (`clock.c:479`, `pcm.c:243`).
- **No implicit-feedback pairing:** Linux's Roland rule needs asynchronous endpoints
  (`implicit.c:158`, `188`). These declare no synchronisation type.
- **Delays:** none, only 5-second control timeouts.
- **Stream start:** the interface is set to altsetting 0, then 1 (`endpoint.c:1502-1512`).
- **Resume:** nothing is re-sent to activate the device (`card.c:1268-1307`).
- **After a USB reset:** the core re-sends `SET_CONFIGURATION` and any non-zero altsettings
  (`drivers/usb/core/hub.c:6273`, `6293-6309`).
- The match is on VID:PID (`quirks-table.h:655`); no boot quirk applies (`quirks.c:1629`, `1697`).

## MIDI data

Ordinary 4-byte USB-MIDI event packets (`midi.c:383-395`, `569-581`). Linux assigns three
cables each way: 0 = Part A, 1 = Part B, 2 = MIDI port (`quirks-table.h:663`,
`midi.c:1682-1685`). The device has no descriptor that states this. **[source]**

First test, 2026-12-30 10:34, interface 2 in altsetting 0, endpoint `0x02`, one second apart:

| Packet | Meaning | Result |
|---|---|---|
| `09 90 3C 64` | cable 0, channel 1, middle C on, velocity 100 | 4 of 4 bytes accepted |
| `08 80 3C 40` | cable 0, channel 1, middle C off | 4 of 4 bytes accepted |

The note was heard. This also confirms that cable 0 reaches the synth.

Second test (`sc-d70-midi-test`), same interface state. The device accepted every packet:

- `parts`: trumpet selected on cable 1 only, then middle C on cable 0 and on cable 1. Piano
  then trumpet was heard, so cables 0 and 1 reach separate parts, as Linux assumes.
  **[observed]** Cable 1 was set back to piano.
- `out`: middle C on cable 2, for the MIDI OUT port. Confirmed by the loop test below.
- `listen`: prints what arrives on endpoint `0x82`.
- `loop`, with a cable from MIDI OUT to MIDI IN: sent `29 9A 43 2D` and `28 8A 43 40` on cable
  2, and received the same MIDI bytes back on cable 2. Nothing repeated afterwards.
  **[observed]** A note sent to MIDI OUT earlier, without the cable, was followed by no input.

All of this ran in altsetting 0, so basic MIDI input does not need Linux's switch to
altsetting 1.

## The bridge, replaced by the plug-in

It was removed from this Mac on 2026-12-31, after the plug-in had passed the same tests; see `midi-plugin/README.md`. Its
source stays in `usb-descriptor-dump`. What follows is the record.

`sc-d70-bridge` is an ordinary command-line program. While it runs, apps see these ports:

| To the SC-D70 | From the SC-D70 | Cable |
|---|---|---|
| SC-D70 Synth A | SC-D70 Synth A | 0 |
| SC-D70 Synth B | SC-D70 Synth B | 1 |
| SC-D70 MIDI Out | SC-D70 MIDI In | 2 |

It configures the device if needed and keeps retrying while it is missing. The ports stay
visible meanwhile, and MIDI sent to them is dropped. It needs exclusive use of the MIDI
interface, so stop it before running `sc-d70-note` or `sc-d70-midi-test`.

Tested 2026-12-30 with a separate CoreMIDI client, MIDI OUT cabled to MIDI IN. Every byte came
back unchanged and in order: **[observed]**

| Sent | Bytes | Time |
|---|---|---|
| one note on, one note off | 3 each | 3 ms each, round trip |
| SysEx | 300 | 98 ms |
| SysEx | 5,000 | 1,591 ms |
| 1,000 controller messages | 3,000 | 638 ms |

The long SysEx ran at MIDI cable speed (3,125 bytes per second) with nothing lost, so the device
holds the Mac back when its buffer is full. The controller messages went faster than 3-byte
messages can on a MIDI cable, which suggests the SC-D70 uses running status on MIDI OUT.
**[inferred]**

Power cycle while the bridge ran: it noticed the loss, waited, found the unit unconfigured,
configured it and reconnected without help. All the loop tests above then passed again.
Notes sent through the bridge to Synth A and Synth B were then confirmed by ear.
**[observed]**

### Ran at login

From 2026-12-30 to 31 it ran as a launchd agent for this user, `local.sc-d70-bridge`, without admin rights. launchd restarted
it when it was killed. **[observed]** The agent is still marked as disabled in launchd; before installing it again:

    launchctl enable gui/$(id -u)/local.sc-d70-bridge

### Why not a driver

- **DriverKit extension (DEXT):** Apple must grant the entitlements. Its instructions say to
  gather "Your company's hardware vendor ID". The pages read do not say whether a request for
  another company's ID would be refused. Testing without the grant means turning off security
  checks.
  (developer.apple.com: Requesting Entitlements for DriverKit Development; Debugging and testing
  system extensions; both read 2026-12-30.)
- **CoreMIDI driver plug-in:** a bundle in `~/Library/Audio/MIDI Drivers` that the MIDI server
  loads (`CoreMIDI/MIDIDriver.h`). Not a DEXT. It could show the SC-D70 as a real device in Audio
  MIDI Setup. This is what `midi-plugin/` now does.
- **Audio, later:** an AudioServerPlugIn in `/Library/Audio/Plug-Ins/HAL`
  (`CoreAudio/AudioServerPlugIn.h`) is the matching non-DEXT route. Its header allows opening
  standard IOKit user clients. Untested here.

### Not tested

Pulling the USB cable while it runs, input on the Synth A and
B ports, and heavy traffic on several ports at once.

## Audio

First recording test, 2026-12-30 (`sc-d70-audio-test record`), interface 1 in altsetting 1, while
the synth played a 440 Hz flute note and the MIDI bridge kept running:

- 4,000 packets of 288 bytes, one per ms, no errors. That is 48 frames of 6 bytes. **[observed]**
- Read as 24-bit little-endian in 3 bytes, the data is a steady noise floor near -95 dBFS. Read as
  24-bit big-endian or 16-bit, it is full-scale noise. So 3-byte little-endian is right for
  recording. **[inferred]** Playback has the same format descriptor.
- The flute note was missing until the unit was switched to **INST+WAVE**. It then appeared at
  exactly 440 Hz, about -38 dBFS, which confirms the format. **[observed]**
- The unit runs on its own clock, about 3 parts per million slower than this Mac's (47,999.85 Hz over
  10 minutes). A few packets carry 47 or 49 frames instead of 48. **[observed]**

Playback test in INST+WAVE mode, interface 0 in altsetting 1, 48 frames per packet:

- One second of silence, then a 440 Hz tone for two seconds at -40 dBFS peak: 3,000 packets, no
  errors. **[observed]**
- The repeated tone was confirmed by ear, with **USB AUDIO LEVEL** on the unit at maximum and the
  headphone volume high. It was quiet by design: -40 dBFS is 1% of full scale. **[observed]**
- Playback also comes back in the USB recording, 9.4 ms later. This allows playback to be checked without
  listening. **[observed]**
- **USB AUDIO LEVEL** scales that copy digitally. In the middle position it is bit for bit the same. At
  maximum every sample is multiplied by 127/64 and rounded down, about 6 dB louder. **[observed]** So loud
  audio should clip at maximum, and the middle is the better everyday setting. **[inferred]** The owner
  reports the knob was in the middle for the exact-copy tests; an earlier note here said maximum.
- Two 10-minute runs in both directions at once: no USB errors and no glitches. **[observed]**

The sound device is built in `audio-driver/`, adapted from the MIT-licensed BOSS GT-10 driver by Lukas
Malkmus. It is installed on this Mac. Results, limits and next steps are in `AUDIO-PLAN.md`.

## macOS approach

Settled by the tools: an ordinary process, without root or entitlements, can open the device,
read descriptors, configure it, open the MIDI interface and write to it. Logitech G HUB's open
client did not block any of this.

1. Done: read-only descriptor dump (`usb-descriptor-dump`).
2. Done: configure the device (`usb-configure`).
3. Done: all three MIDI cables, output and input (`sc-d70-note`, `sc-d70-midi-test`).
4. Done: the CoreMIDI bridge (`sc-d70-bridge`), since replaced by the MIDI plug-in (`midi-plugin`).
5. Built and installed: the audio driver (`audio-driver`).
6. Built: SC-D70 Monitor (`monitor`), a menu bar app that plays the unit through the Mac's current output.
   It can start by itself when MIDI arrives and stop when idle (Automatic). Installed on this Mac; tests are in its README.

No step so far needs SIP, developer mode or boot-argument changes.

The device returns to its unconfigured state after a power cycle. **[observed]** The tools, run from the top folder of
this repository:

    swift run --package-path usb-descriptor-dump usb-descriptor-dump
    swift run --package-path usb-descriptor-dump usb-configure 0582:000c 1
    swift run --package-path usb-descriptor-dump sc-d70-note
    swift run --package-path usb-descriptor-dump sc-d70-midi-test parts
    swift run --package-path usb-descriptor-dump sc-d70-bridge

## Licensing

Many facts in this file were read in the Linux kernel's source, which is GPL-2.0. The code here was written fresh, from the
USB 2.0, UAC1 and USB-MIDI 1.0 layouts, and holds no kernel code. Please keep it that way in changes: facts about the unit
are fine to use, the kernel's code and tables are not.

`audio-driver/` is adapted from an MIT-licensed driver; keep its `LICENSE` with every copy.

## USB captures

All captures can be recorded on the Linux PC with `usbmon` and Wireshark, without rebooting it.
`usbmon` records every device on the bus, including keystrokes from a USB keyboard. Use a port
on a different bus from the keyboard, or filter the file before sharing it.

Setup: run `sudo modprobe usbmon`. Plug the SC-D70 in once, find its bus with
`lsusb -d 0582:000c`, then unplug it. Capture on `usbmonN`, where N is the bus number.

**A. Linux driver.** Start capturing, plug the SC-D70 in, wait 15 seconds. Then check that
`amidi -l` and `aplay -l` list it, and play a few notes and a few seconds of audio. Save as
`linux.pcapng`. This checks the table above against a working system.

**B. Roland driver, in a Windows VM.** Needs the Vista driver installed in the guest. Shut down
audio apps, start the same host-side capture, and plug the SC-D70 in with the VM set to take it.
Save as `windows-vm.pcapng`. This shows whether Roland's driver sends anything Linux does not.

Limits of B:

- Linux sees the device first, so its own requests may appear before the VM's.
- VMware must detach the Linux audio driver. If it cannot, `snd_usb_audio` has to be unloaded,
  which also stops any other USB audio device on that PC.
- VMware documents that it reaches USB devices through Linux's USB device file system, so
  `usbmon` should see the guest's traffic. **[inferred]** If it does not, run USBPcap in the guest.
- No VMware statement on USB audio streaming was found. Judge setup and MIDI from this capture,
  not audio timing.

A capture on real Windows is needed only if B is unclear or fails.

What they should answer:

1. Are there vendor requests (`usb.bmRequestType.type == 2`)? Linux source has none, so any hit
   would change the main result.
2. Does A match the eight requests in the table?
3. Does Windows also choose altsetting 1 for MIDI?
4. Is anything written to endpoint `0x02` before an application sends MIDI?
5. Does the audio data use 3-byte samples, and how many frames are in each packet?
6. Do the three MIDI cable numbers match Linux's mapping?
