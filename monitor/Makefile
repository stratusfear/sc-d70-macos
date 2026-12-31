# Ad-hoc by default. macOS ties the Microphone permission to the signature, so
# after a rebuild it asks again, unless SIGN names a real identity.
SIGN ?= -
APP   = build/SC-D70 Monitor.app

.PHONY: help test app icon install uninstall clean

help:
	@echo "test       all tests, on simulated devices"
	@echo "app        build the app in build/"
	@echo "icon       draw App/AppIcon.icns again from App/icon.swift"
	@echo "install    copy it to ~/Applications and open it"
	@echo "uninstall  quit it and remove it"

test:
	swift test

app:
	swift build -c release
	rm -rf "$(APP)"
	mkdir -p "$(APP)/Contents/MacOS" "$(APP)/Contents/Resources"
	cp App/Info.plist "$(APP)/Contents/"
	cp App/AppIcon.icns "$(APP)/Contents/Resources/"
	cp .build/release/sc-d70-monitor "$(APP)/Contents/MacOS/"
	codesign --force --sign "$(SIGN)" "$(APP)"

icon:
	swift App/icon.swift App/AppIcon.icns

install: app
	-pkill -x sc-d70-monitor && sleep 1
	mkdir -p ~/Applications
	rm -rf ~/Applications/"SC-D70 Monitor.app"
	cp -R "$(APP)" ~/Applications/
	open ~/Applications/"SC-D70 Monitor.app"

uninstall:
	-pkill -x sc-d70-monitor
	rm -rf ~/Applications/"SC-D70 Monitor.app"

clean:
	rm -rf build .build
