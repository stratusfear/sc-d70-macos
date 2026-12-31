# Roland SC-D70 on modern Macs

Makes the Roland SC-D70 sound module (USB ID `0582:000c`) work over USB with current macOS, for MIDI and for
audio. macOS by itself does nothing with the unit.

This is an independent project, not made or endorsed by Roland. It has been tested with **one unit on one Mac**;
see [What was tested](#what-was-tested).

## The three parts

| Part | Folder | What it does |
|---|---|---|
| Audio driver | [`audio-driver`](audio-driver/README.md) | Makes the unit a stereo sound input and output, 24-bit at 44.1 or 48 kHz, for any Mac app |
| MIDI plug-in | [`midi-plugin`](midi-plugin/README.md) | Makes the unit a MIDI device: Synth A, Synth B, and the MIDI OUT and MIDI IN sockets |
| SC-D70 Monitor | [`monitor`](monitor/README.md) | A menu bar app that plays the unit's sound through whatever output the Mac is using |

The audio driver and the MIDI plug-in work without each other. SC-D70 Monitor needs the audio driver. Its Automatic
mode, and its option to play MIDI IN on Synth B, also need the MIDI plug-in.

## What you need

- A Roland SC-D70. No other unit is supported.
- A Mac with Apple silicon. The MIDI plug-in and SC-D70 Monitor are built for macOS 13 or later, and the audio driver
  for the macOS version of the Mac that builds it. Only macOS 27.3 has been tried.
- Apple's developer tools, because you build the parts yourself; there are no ready-made downloads. Install Xcode, or
  the smaller command line tools with `xcode-select --install`. The tests of SC-D70 Monitor need the full Xcode.
- An administrator password, for the audio driver only.

You do not need to turn off or loosen any macOS security setting, or have an Apple developer account.

## Build and install

Get a copy of this repository and open Terminal in its top folder. Install only the parts you want, in this order.

### 1. Audio driver

**This stops all sound on the Mac for a few seconds.** Turn your headphones or speakers down first, and switch the
unit on. It asks for your administrator password.

```bash
make -C audio-driver driver-check
```

It builds the driver, installs it in `/Library/Audio/Plug-Ins/HAL`, restarts the Mac's audio service, and ends with
`VERDICT: loaded` if it worked. "SC-D70" then appears in System Settings > Sound.

On the unit, choose **INST+WAVE** as the source, or the Mac records silence from the synth. The unit forgets this each
time it is switched off. Leave the **USB AUDIO LEVEL** knob in the middle, where it passes audio unchanged.

### 2. MIDI plug-in

**This interrupts MIDI in all apps.** You may have to reopen apps that use MIDI. No password is needed.

```bash
make -C midi-plugin install
```

It is installed for your user only, in `~/Library/Audio/MIDI Drivers`. The unit then appears in Audio MIDI Setup.

### 3. SC-D70 Monitor

```bash
make -C monitor install
```

It is copied to `~/Applications` and opened, and shows up in the menu bar. macOS asks whether it may use the
microphone, because the unit's sound reaches the Mac as an audio input. The app records nothing. macOS may ask again
after you rebuild the app.

## Remove

| Part | Command | Note |
|---|---|---|
| SC-D70 Monitor | `make -C monitor uninstall` | Switch off "Open at login" in the app first, if you had it on |
| MIDI plug-in | `make -C midi-plugin uninstall` | Interrupts MIDI in all apps |
| Audio driver | `make -C audio-driver driver-uninstall` | Asks for your password and stops all sound for a few seconds |

## Known limits

- **Delay.** Audio takes about 131 ms from the Mac to the unit and back at 48 kHz, plus the app's own buffers. That
  is fine for playback and recording, but not for hearing yourself play through the Mac. Use the unit's own headphone
  output for that.
- **No volume control on the Mac** for the unit. Use its own knobs. SC-D70 Monitor has a volume of its own.
- **The sample rate** is chosen with a switch on the unit's front and takes effect the next time it is switched on.
  Apps cannot change it.
- **Automatic mode cuts the first moment.** After a pause, SC-D70 Monitor needs about 0.1 s to start, so a song that
  opens straight on a note loses part of it. The On setting avoids this.
- **MIDI IN on the unit.** Depending on how the unit was switched on, its synth plays MIDI from USB or from the MIDI IN
  socket, not both. SC-D70 Monitor can pass MIDI IN on to Synth B.
- **MIDI is dropped, not saved up,** while the unit is off.
- **How the unit talks over USB was worked out** from the unit itself and from facts in the Linux driver's source. It
  has not been compared with a recording of Roland's own Windows driver.

## What was tested

One SC-D70, on one Mac with Apple silicon and macOS 27.3, on 30 and 31 December 2026.

| Part | Tested |
|---|---|
| Audio driver | Sound sent out through the unit and recorded back was identical, sample for sample, for 30 minutes at 44.1 kHz and for the first 39 minutes of a longer run at 48 kHz. It carried on after switching the unit off and on and after Mac sleep |
| MIDI plug-in | Everything sent through a cable from MIDI OUT to MIDI IN came back complete and in order. It reconnected by itself after 11 of 11 power cycles, and after Mac sleep |
| SC-D70 Monitor | Checked by ear with MIDI files and a keyboard, at 48 and 44.1 kHz. It carried on after power cycles, Mac sleep and a change of output |

Not tested: Intel Macs, other macOS versions, pulling the USB cable, recording in a real music app, changing the
sample rate while audio plays, Mac sleep on battery or for hours, and runs of many hours.

The details, including what failed on the way, are in [`AUDIO-PLAN.md`](AUDIO-PLAN.md) for audio and in the README
files of the other two parts.

To run the automatic tests, which need no unit and install nothing:

```bash
make -C audio-driver check
```

```bash
make -C midi-plugin check
```

```bash
make -C monitor test
```

## Other Roland units

Only the SC-D70 is supported, because it is the only unit there is to test with. If you want to try another one:

- `usb-descriptor-dump` has small command line tools that show how a unit describes itself over USB.
- `midi-plugin/Sources/Unit.h` holds everything the MIDI plug-in knows about the SC-D70.
- In the audio driver, the unit's USB ID is in `Driver/SCD70USBDevice.cpp` and `Driver/Info.plist`, and its name,
  sample rates and delay are in `Driver/SCD70Audio.c`.

A unit that differs in more than these values needs new code.

## What else is here

| Item | What it is |
|---|---|
| [`SUMMARY.md`](SUMMARY.md) | What was found out about the unit, and how |
| [`AUDIO-PLAN.md`](AUDIO-PLAN.md) | The audio driver's design and test results |
| `sc-d70-descriptors.txt` | How the unit describes itself over USB |
| `usb-descriptor-dump` | Test tools, and the older MIDI bridge that the MIDI plug-in replaced |

## Licence and credits

This project is under the MIT License; see [`LICENSE`](LICENSE). You may use, change and share it, also in other
projects, as long as the licence text stays with it. If you improve it, or get another Roland unit working, please
consider sharing that too. It is not required, but it would help others who still use these units.

The audio driver is adapted from
[boss-gt-10-driver-macos](https://github.com/lukasmalkmus/boss-gt-10-driver-macos), Copyright (c) 2026 Lukas Malkmus,
also under the MIT License. Its own [`audio-driver/LICENSE`](audio-driver/LICENSE) must stay with every copy.

The Linux kernel's driver served as a source of facts about the unit. No code was copied from it.
