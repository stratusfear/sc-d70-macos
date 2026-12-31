# SC-D70 audio driver for macOS

An audio plug-in (AudioServerPlugIn) that makes the Roland SC-D70 a stereo input and output, at 44.1 or
48 kHz. Not made or endorsed by Roland.

Adapted from [boss-gt-10-driver-macos](https://github.com/lukasmalkmus/boss-gt-10-driver-macos), commit
`85bc688`, Copyright (c) 2026 Lukas Malkmus, under the MIT License in `LICENSE`. Keep that file with any
copy. What was changed, the test results and the open points are in `../AUDIO-PLAN.md`.

| Command | What it does |
|---|---|
| `make check` | format check, static analyzer and all tests; touches no hardware |
| `make driver` | builds `build/SCD70Audio.driver` |
| `make host-sim` | builds the test that runs the plug-in on the unit without installing it |
| `make hal-loopback` | builds the test that uses the installed plug-in as an app would |
| `make driver-check` | installs it and reports whether it loaded (admin password, interrupts Mac audio) |
| `make driver-uninstall` | removes it |

`make host-sim` and `make usb-probe` need the unit to themselves: remove the installed plug-in first.
