CORE    = Sources/Link.c Sources/Packets.c Sources/Queue.c Sources/Activity.c
WARN    = -Wall -Wextra -Werror
MAC     = -arch arm64 -mmacosx-version-min=13.0
MEMORY  = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
THREADS = -O1 -g -fsanitize=thread -fno-sanitize-recover=all

# Ad-hoc by default, which this Mac's MIDI server accepts.
SIGN   ?= -
BUNDLE  = build/SCD70MIDI.plugin
PLACE   = $(HOME)/Library/Audio/MIDI Drivers

.PHONY: help check fmt fmt-check analyze test test-unit plugin tools install uninstall clean

help:
	@echo "check      format, static analyzer and all tests; touches neither the unit nor your MIDI setup"
	@echo "test-unit  connects to the real unit many times; only with neither plug-in nor bridge running; silent"
	@echo "plugin     build the plug-in"
	@echo "tools      build midi_check, which tests the ports, and remove_device"
	@echo "install    install it for this user and restart the MIDI server; interrupts MIDI in all apps"
	@echo "uninstall  remove it and its device, and restart the MIDI server; interrupts MIDI in all apps"
	@echo "log        what the plug-in reported in the last hour"

check: fmt-check analyze test

fmt:
	xcrun clang-format -i */*.c */*.h */*.m

fmt-check:
	xcrun clang-format --dry-run --Werror */*.c */*.h */*.m

analyze:
	@# The analyzer succeeds even when it finds something, so count its warnings.
	@mkdir -p build
	@for f in Sources/*.c Driver/*.c Tools/*.c Tests/*.c; do \
		$(CC) --analyze -Xanalyzer -analyzer-output=text -std=gnu11 $$f -o /dev/null; done 2> build/analysis.txt
	@$(CC) --analyze -Xanalyzer -analyzer-output=text -fobjc-arc Driver/USB.m -o /dev/null 2>> build/analysis.txt
	@if grep -E "warning:|error:" build/analysis.txt; then exit 1; fi
	@echo "static analyzer: clean"

test: plugin
	$(CC) -std=c11 $(WARN) $(MEMORY) -o build/packets Tests/PacketTests.c Sources/Packets.c && ./build/packets
	$(CC) -std=c11 $(WARN) $(MEMORY) -o build/queue Tests/QueueTests.c Sources/Queue.c Sources/Activity.c && ./build/queue
	$(CC) -std=c11 $(WARN) $(MEMORY) -o build/link Tests/LinkTests.c $(CORE) && ./build/link
	$(CC) -std=c11 $(WARN) $(THREADS) -o build/link-threads Tests/LinkTests.c $(CORE) && ./build/link-threads
	$(CC) -std=gnu11 $(WARN) -o build/load Tests/LoadTest.c -framework CoreFoundation -framework CoreMIDI
	./build/load $(BUNDLE)

test-unit: plugin
	$(CC) -std=gnu11 $(WARN) -o build/reconnect Tests/ReconnectTest.c $(CORE) build/USB.o \
		-framework Foundation -framework IOKit -framework IOUSBHost
	./build/reconnect

plugin:
	mkdir -p $(BUNDLE)/Contents/MacOS
	cp Driver/Info.plist $(BUNDLE)/Contents/
	$(CC) -fobjc-arc $(WARN) $(MAC) -O2 -c -o build/USB.o Driver/USB.m
	$(CC) -std=gnu11 $(WARN) $(MAC) -O2 -fvisibility=hidden -bundle -o $(BUNDLE)/Contents/MacOS/SCD70MIDI \
		Driver/PlugIn.c $(CORE) build/USB.o \
		-framework CoreFoundation -framework CoreMIDI -framework Foundation -framework IOKit -framework IOUSBHost
	codesign --force --sign "$(SIGN)" --timestamp=none $(BUNDLE)

tools:
	mkdir -p build
	$(CC) -std=gnu11 $(WARN) $(MAC) -O2 -o build/midi_check Tools/midi_check.c -framework CoreFoundation -framework CoreMIDI
	$(CC) -std=gnu11 $(WARN) $(MAC) -O2 -o build/remove_device Tools/remove_device.c -framework CoreFoundation -framework CoreMIDI

# The server starts again as soon as an app uses MIDI. Apps that are open may
# need to be opened again.
install: plugin
	mkdir -p "$(PLACE)"
	rm -rf "$(PLACE)/SCD70MIDI.plugin"
	cp -R $(BUNDLE) "$(PLACE)/"
	-killall MIDIServer

uninstall: tools
	rm -rf "$(PLACE)/SCD70MIDI.plugin"
	-killall MIDIServer
	sleep 1
	./build/remove_device

.PHONY: log
log:
	@/usr/bin/log show --last 1h --info --style compact --predicate 'subsystem == "io.github.stratusfear.sc-d70-midi"' | cut -c1-200

clean:
	rm -rf build
