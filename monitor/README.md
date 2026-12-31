# SC-D70 Monitor

A menu bar app that plays the SC-D70's stereo USB input live through the Mac's current sound output, so MIDI
played on the unit can be heard on the Mac's speakers, a DAC, or whatever is chosen. It is our own code, and needs the driver in
`../audio-driver`.

## Behaviour

- Off, Automatic or On, which is remembered. "Open at login" is an option.
- "Play MIDI IN on Synth B" is another, off at first and remembered. See below.
- Automatic plays while the unit is in use, and otherwise waits without using any audio. See below.
- Follows the Mac's output device within about a second. Never changes the output or any rate.
- Silent while the Mac's output is the SC-D70, or a combined device that contains it, because that would feed back.
- Carries on by itself after a power-on, a rate change, sleep, or an unplugged output. The unit has to be
  in INST+WAVE.
- Its own volume, from silent to +12 dB. It starts at 0 dB, which leaves the level alone, and snaps to it nearby. A limiter acts
  only on what would clip.
- Uses the Microphone permission under its own name. While on, macOS shows the orange dot and does
  not sleep by itself. While Automatic waits, neither applies.

Not goals: recording, effects, low delay for playing keys live.

## Approaches considered

| Approach | Verdict |
|---|---|
| Two CoreAudio devices joined by our own resampler | **chosen:** any two rates, changes no settings |
| macOS aggregate device with drift correction | needs both devices at one rate, so it would change the output's |
| Third-party app | another dependency, and nothing learned about our driver |
| The driver handing audio to the app directly | avoids the Microphone permission by opening the unit's input to every program |

## How it works

`MonitorCore` (C, runs on the audio threads, no locks or allocation) holds a ring of input frames. Each input block carries the time
its first frame was recorded, and each output block the time it will be heard. So the frame that belongs
at every moment is known exactly: the one recorded a fixed delay earlier. The reader steers to that
position by at most 0.1% in speed, through a 96-tap windowed-sinc resampler. More than 5 ms off for a
quarter of a second, it fades out and starts again at the right place.

`MonitorKit` (Swift) reads the devices, decides what should be playing, and builds or tears down the pair when
something changes. `sc-d70-monitor` is the menu.

## Use

| Command | What it does |
|---|---|
| `make install` | builds it, copies it to `~/Applications` and opens it; no admin password |
| `make uninstall` | quits and removes it |
| `make icon` | draws the icon again from `App/icon.swift` |
| `make test` | all tests, on simulated devices |

macOS ties the Microphone permission to the exact build, so it may ask again after a rebuild.

`.build/release/sc-d70-monitor --headless 20` runs it without the menu and prints what it does each second.

## MIDI IN on Synth B

For a keyboard on MIDI IN while the unit takes its MIDI from USB: the synth then ignores MIDI IN. The switch has the Mac send everything from
"SC-D70 MIDI In" to "SC-D70 Synth B", so a file on Synth A keeps its own 16 channels. A file that uses both synths can still change the
keyboard's sound.

- Works in every mode, also in Off: on the unit's own headphones the sound does not go through the Mac's audio. Through the Mac it is about
  72 ms late, which is needed against dropouts.
- The app does the forwarding, so it ends with the app, also after a crash. The MIDI server offers to do it (a thru connection), and Apple's
  header says such a connection ends with the program that made it. On macOS 27.3 it does not: one made without an owner name stayed after its
  program had exited or been killed. Other programs can use both ports meanwhile. One that also passes the keyboard on to Synth B doubles every note.
- Switching it off, or quitting, sends pedal up and all notes off to all channels of Synth B, in case a key is down. In Automatic that is
  left out when switching it off while idle, because it would start the sound.
- Needs the plug-in in `../midi-plugin`, and says so in the panel if it is missing. If the MIDI server restarts, the app reopens itself as described
  under Automatic. In On it waits until the unit has been silent for 10 s.

`--headless 60 --midi-in` tries it without the menu and without sound through the Mac.

## Automatic

Needs the plug-in in `../midi-plugin`, which announces MIDI as a Darwin notification, `io.github.stratusfear.sc-d70.midi-activity`. The announcement says only that
there was some.

- Starts when MIDI goes to Synth A or B, or arrives at MIDI IN.
- Stops after 5 minutes without MIDI and without sound above -80 dBFS. The level is taken as it arrives, so the
  volume slider does not matter. The unit sends exact silence when nothing plays. Time asleep does not count.
- Changing from On to Automatic lets what is playing run on until it has been idle.
- Does not start for notes or demo songs played on the unit's own panel, or for sound the Mac plays into the unit. Both do keep it
  running. Choose On for those.
- Once it has been chosen, and until the app quits, the app is a CoreMIDI client, which itself needs to send and receive nothing. Without one, macOS would stop the
  plug-in, and a keyboard on MIDI IN would go unnoticed.
- If the MIDI server crashes or is restarted, which installing the plug-in also does, the app reopens itself once nothing plays, at most
  once a minute. On macOS 27.3 a program that has lost the server gets error -2 from every CoreMIDI call from then on, also after another
  program has brought the server back. Tried without success: a new client with the old one kept or disposed, on the main thread, and
  `MIDIRestart`. A new program connects at once.

`--headless 60 --automatic --idle 20` tries it with a shorter limit and prints how long each start took.

Tested on 31 December 2026 without sound, using identity questions to the unit: 20 of 20 starts, sound possible 77 to 126 ms after
MIDI arrived; stopped 21.8 s after the last MIDI with a limit of 20 s; no audio in use while waiting. Another copy of the
app kept both devices running meanwhile.

**Known limit: the first moment after a pause is cut.** From rest, sound was possible 124 ms after MIDI arrived (one run): each
device takes 50 to 60 ms to start, one after the other. The owner heard only part of the first note of a file that starts straight
on a note. Files that open with setup messages or a short rest hide it. Left as it is, by the owner's choice. The plug-in could hide
it by delaying all MIDI by about 0.1 s after a pause and letting that shrink to nothing over some seconds. Holding back only the first notes would
bunch them up, and could squeeze out the pause that the unit needs after a reset message.

Installed app, power switch, 31 December 2026, both with the owner listening:

- Unit off and on while waiting: the app went on waiting, and the next song started it.
- Unit off and on during a song: audio was running again 0.25 s after the unit was back on USB, without touching the app.
- Mac asleep for about a minute while waiting, on mains power, with a 46 s dark wake: nothing kept the Mac awake for the app, and it did
  not touch the audio devices during the dark wake. The plug-in was connected again within 0.1 s of waking, and the next song
  started the sound.
- The Mac's output changed to the built-in speakers while waiting: the next song came out of the speakers, and followed back to
  the external DAC during the song.
- Stopping: 5 min 1 s after the last MIDI. One stop came 6 min 32 s after the test's own MIDI, and 5 min 1 s after a MIDI player
  was opened and quit again. Probably the player sent something to the unit's ports then; that was not recorded.
- The unit's audio was running 79 ms after the question following 11 minutes of waiting, and 82 and 73 ms after waits of 20 s: macOS does not
  slow the waiting app down. The Mac's output started after that, so this is not yet the time until sound can play.
- MIDI server restarted while waiting, with the version before the app could reopen itself: it did not reconnect. MIDI from a program on
  the Mac still started it, because that program brought the server and the plug-in back. A keyboard on MIDI IN alone would not have.
  With the version that reopens itself: one restart while waiting. A new copy was running and connected to MIDI 1.2 s later, without asking
  for the Microphone again, and MIDI started it.
- The owner's keyboard on MIDI IN, with no program using MIDI but the app itself: the first notes started it. Nothing arrived during
  8 s without playing, so this keyboard could not show that the "active sensing" some keyboards repeat is ignored. The plug-in's own
  tests cover that.
- The owner's observation: how the unit was powered on decides where its synth listens. Either it plays MIDI from USB, and MIDI IN only
  reaches the Mac, or it plays MIDI IN and ignores MIDI from USB. So in the USB mode a keyboard starts Automatic but makes no sound,
  unless something on the Mac passes its MIDI on to Synth A or B.
- Sound through the Mac is about 72 ms behind the unit's own output (calculated at 48 kHz with an external DAC); 48 ms of that is the safety
  offset of the audio driver's input.
- "Play MIDI IN on Synth B" in the installed app, with the owner's keyboard and Automatic: the first notes started the sound and the keyboard played
  on Synth B, also after the unit had been off for 6 s. With the switch off, the keyboard still played. The cause was a thru connection
  left behind by a trial program that had been stopped, not the app's own, but the app used the same method and would have left one if it had
  been killed. It now does the forwarding itself. That version, killed while passing on, left nothing behind. Installed, it played
  the keyboard only while the switch was on.
- Automatic with the unit at 44.1 kHz: after its power-on the unit reported 44.1 kHz, a song to Synth A started the sound, and it
  sounded right to the owner through an external DAC at 48 kHz.

## Test results, 30 December 2026

With the owner's MIDI files, unit and output both at 48 kHz:

- Sound and switch confirmed by ear on an external DAC.
- The Mac's output moved to the built-in speakers and back during playback; the sound followed in under a
  second each time.
- One brief dropout in 5 min 46 s (22:52:49): the monitor counted itself more than 5 ms out of place and
  restarted. **Cause not found.** Later measurements of both devices' clocks, looking for the same thing:
  85 s with on-device AI starting every 12 s (worst step 0.5 ms) and 5 min while the owner cycled the
  unit's sources (worst step 0.2 ms). No skipped blocks in either. The nearest AI start to the dropout was
  45 s earlier. A single skipped block at that moment cannot be ruled out.
- Since then the monitor keeps playing through errors shorter than a quarter of a second. That is tested
  on simulated devices only; the dropout has not been reproduced on the real ones.

- Two power cycles by the owner during playback, 20.5 s and 9.7 s off USB. Each time the app stopped its
  audio within 0.25 s and was running again 0.35 s after the unit reappeared, without being touched; the MIDI bridge
  reconnected too. The owner heard the sound return (after choosing INST+WAVE, which the unit needs after
  every power-on).

- Mac sleep during playback, on mains power: about 45 s in all, with a 21 s dark wake (macOS awake with the
  screen off) in the middle. Input and output were running again 1.6 s after the final wake, without being
  touched; the bridge reconnected, and the owner heard the sound return. During the dark wake the app
  restarted its input every 2 to 12 s while the output stayed stopped. The Mac still went back to sleep. Not
  investigated: whether those restarts lengthen dark wakes.

## Fixed on 31 December 2026: the app could freeze when the unit returned

After some power cycles the app started the unit's input and never got further: no sound, no status change, and
Quit hung. The owner caught it twice, at 00:35:12 and 00:43:29; the second time a stack sample of the frozen app
showed the cause.

- The engine's queue was inside `AudioDeviceStart`, waiting for macOS's lock on the unit.
- macOS held that lock while it announced a change of the unit, and waited to deliver the announcement on the queue
  the app had given for it: the same engine queue.

This was the app's fault. A listener's queue must never wait for the audio system, so announcements now have a queue of
their own, which only passes them on. Quitting no longer waits more than 2 s for the engine.

Checked: a small program with the old arrangement locked up at once in 3 of 3 runs, and with two queues ran over 1,200
starts amid 5,000 announcements. `EngineTests` fails on the old code. Then six power cycles
by the owner with the fixed app, 6 to 10 s off USB each: sound running again 0.36 to 0.42 s after the unit reappeared, every
time. Before the fix it froze in 2 of 7.

Mac sleep with the fixed app, 31 December 2026: 64 s, of which 45 s a dark wake. Input and output were running again within a
second of the final wake. During the dark wake the input again restarted about every 8 s, while the output could not start.

Not tested: a long sleep, or sleep on battery; hours of use.
