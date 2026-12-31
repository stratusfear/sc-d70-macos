# SC-D70 MIDI plug-in for macOS

Makes the Roland SC-D70 a MIDI device on the Mac: it appears in Audio MIDI Setup, and every MIDI app can use
it. macOS's MIDI server loads it when an app needs MIDI. No admin password, no login item, no change to
security settings. Not made or endorsed by Roland.

| To the unit | From the unit |
|---|---|
| SC-D70 Synth A | SC-D70 Synth A |
| SC-D70 Synth B | SC-D70 Synth B |
| SC-D70 MIDI Out (the socket) | SC-D70 MIDI In (the socket) |

The ports stay listed while the unit is off; MIDI sent meanwhile is dropped. The plug-in reconnects by itself.

## Use

| Command | What it does |
|---|---|
| `make check` | format, static analyzer and all tests; touches neither the unit nor your MIDI setup |
| `make install` | installs it in `~/Library/Audio/MIDI Drivers`; **interrupts MIDI in all apps** |
| `make uninstall` | removes it and the device it added; **interrupts MIDI in all apps** |
| `make test-unit` | connects to the real unit 44 times; silent; only while neither plug-in nor bridge runs |
| `make tools` | builds `build/midi_check`, which tests the ports, and `build/remove_device` |
| `make log` | what the plug-in reported in the last hour |

It needs a Mac with Apple silicon, macOS 13 or later, and Apple's command line tools. If the older
`sc-d70-bridge` runs, stop it first: it uses the same ports and the same USB interface.

`midi_check ports`, `identity <count>` and `busy` are silent and need only the unit. `loop` needs a MIDI cable
from MIDI OUT to MIDI IN.

## How it works

- `Sources/Unit.h` holds everything particular to the SC-D70. **For another unit, start there.** A unit that
  differs in more than those values, such as its packet format, needs new code too.
- `Sources/Link.c` keeps the unit connected and moves MIDI both ways. It is plain C, tested against a fake unit.
- `Sources/Packets.c`, `Queue.c` and `Activity.c` are its parts.
- `Driver/USB.m` talks to the unit through IOUSBHost. `Driver/PlugIn.c` talks to the MIDI server.

MIDI that arrives while the unit is still connecting is held for up to 3 s. When the server stops the plug-in,
up to 5 s go to sending what is left. So a program that sends more than about 30 KB to MIDI Out and quits at
once can lose the end, unless another MIDI app is open.

USB numbers its packets 0, 1, 0, 1 on both sides. Clearing a pipe resets only the Mac's count, and the unit then drops
the next packet as a repeat. macOS does not let the plug-in reset the unit's count. So a pipe is cleared only after it failed;
after such a failure one message may still be lost.

While MIDI flows to either synth part or arrives at MIDI In, the plug-in posts the Darwin notification
`io.github.stratusfear.sc-d70.midi-activity`, at most once a second, without content. SC-D70 Monitor uses it for its Automatic mode.

## Status

Installed and tested with the unit on 2026-12-31, macOS 27.3:

- All ports there, with the bridge's IDs, and the device is listed once.
- Identity questions: 200 of 200 answered, slowest 13 ms. With MIDI Out kept full: 20 of 20, slowest 4.4 s; the bridge took
  as long.
- The MIDI server started 16 times; the first question after opening MIDI was always answered. The first version lost
  it in 1 of 5 starts, which led to the packet numbering above and to `make test-unit`.
- Uninstalling removed the device, and the bridge worked again with the same IDs.
- The activity notification arrives.
- Music played by the owner sounded right; the log shows nothing dropped and no reconnect.
- Eleven power cycles by the owner: connected again every time, in the eight that were timed 0.09 to 0.57 s after the unit
  reappeared. After the first two, 50 of 50 questions answered, and 20 of 20 with MIDI Out kept full.
- Mac sleep, 64 s including a 45 s dark wake: the MIDI server stopped the plug-in and started it again on waking, and it
  was connected within a second of the wake. After that 50 of 50 questions answered.
- A MIDI cable from MIDI OUT to MIDI IN, four runs of 8,306 bytes: notes, system exclusive of 300 and 5,000 bytes, and 1,000
  controller messages. Every byte came back right and in order. During the last run 100 of 100 questions to the synth were
  answered, slowest 7 ms.

Not tested: a long sleep, or sleep on battery; other Macs and macOS versions.

Written from Apple's headers, our own notes and our own bridge. It contains no code from the Linux kernel or
from other drivers.
