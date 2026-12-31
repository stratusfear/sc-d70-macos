import AVFoundation
import MonitorKit
import ServiceManagement
import SwiftUI

struct MonitorApp: App {
    @StateObject private var model = Model()

    var body: some Scene {
        MenuBarExtra {
            Panel(model: model)
        } label: {
            Image(systemName: model.isPlaying ? "hifispeaker.fill" : "hifispeaker")
                .accessibilityLabel(model.isPlaying ? "SC-D70 Monitor, playing" : "SC-D70 Monitor, not playing")
        }
        .menuBarExtraStyle(.window)
    }
}

@MainActor final class Model: ObservableObject {
    @Published private(set) var status = Status.waiting(.off)
    @Published private(set) var mode: Mode
    @Published private(set) var volume: Volume
    @Published private(set) var passesMIDIIn: Bool
    /// Only while it should: nil until the first try.
    @Published private(set) var passingWorks: Bool?
    @Published private(set) var opensAtLogin = false
    @Published private(set) var loginProblem: String?

    private let engine = Engine()
    private let settings: UserDefaults
    private var isReopening = false

    init(settings: UserDefaults = .standard) {
        self.settings = settings
        mode = Mode.stored(mode: settings.string(forKey: "mode"), on: settings.bool(forKey: "on"))
        volume = (settings.object(forKey: "volume") as? Double).map { Volume(position: $0) } ?? Volume()
        passesMIDIIn = settings.bool(forKey: "passesMIDIIn")
        engine.onStatus = { [weak self] new in MainActor.assumeIsolated { self?.status = new } }
        engine.onMIDILost = { [weak self] in MainActor.assumeIsolated { self?.reopen() } }
        engine.set(volume: volume)
        engine.onPassing = { [weak self] works in
            MainActor.assumeIsolated {
                guard let self, self.passesMIDIIn, self.passingWorks != works else { return }
                self.passingWorks = works
            }
        }
        if passesMIDIIn { engine.set(passing: true) }
        refreshLogin()
        if mode != .off { listen() }
    }

    var isPlaying: Bool { if case .playing = status { return true } else { return false } }

    func set(mode: Mode) {
        self.mode = mode
        settings.set(mode.rawValue, forKey: "mode")
        if mode == .off { engine.set(mode: .off) } else { listen() }
    }

    private func listen() {
        // Asks only the first time. The engine finds out the answer by itself.
        AVCaptureDevice.requestAccess(for: .audio) { [weak self] _ in
            Task { @MainActor in
                // Another mode may have been chosen while macOS was asking.
                if let self { self.engine.set(mode: self.mode) }
            }
        }
    }

    func set(position: Double) {
        volume = Volume(position: position)
        settings.set(volume.position, forKey: "volume")
        engine.set(volume: volume)
    }

    func set(passesMIDIIn wanted: Bool) {
        passesMIDIIn = wanted
        passingWorks = nil
        settings.set(wanted, forKey: "passesMIDIIn")
        engine.set(passing: wanted)
    }

    func refreshLogin() { opensAtLogin = SMAppService.mainApp.status == .enabled }

    func set(opensAtLogin wanted: Bool) {
        loginProblem = nil
        do {
            if wanted { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() }
        } catch {
            loginProblem = error.localizedDescription
        }
        if SMAppService.mainApp.status == .requiresApproval {
            loginProblem = "Allow it in System Settings > General > Login Items."
        }
        refreshLogin()
    }

    func openPrivacySettings() {
        NSWorkspace.shared.open(
            URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Microphone")!)
    }

    /// Opens a second copy of the app, and quits this one once that runs.
    private func reopen() {
        let now = Date().timeIntervalSince1970
        guard !isReopening, Reopening.isAllowed(last: settings.object(forKey: "reopened") as? Double, now: now) else { return }
        isReopening = true
        settings.set(now, forKey: "reopened")
        let how = NSWorkspace.OpenConfiguration()
        how.createsNewApplicationInstance = true
        how.activates = false
        NSWorkspace.shared.openApplication(at: Bundle.main.bundleURL, configuration: how) { app, _ in
            let isOpen = app != nil
            Task { @MainActor in if isOpen { self.quit() } else { self.isReopening = false } }
        }
    }

    func quit() {
        engine.shutDown()
        NSApplication.shared.terminate(nil)
    }
}

struct Panel: View {
    @ObservedObject var model: Model

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            VStack(alignment: .leading, spacing: 6) {
                Text("Play SC-D70 through this Mac").accessibilityHidden(true)
                Picker("Play SC-D70 through this Mac", selection: Binding(get: { model.mode }, set: model.set(mode:))) {
                    Text("Off").tag(Mode.off)
                    Text("Automatic").tag(Mode.automatic)
                    Text("On").tag(Mode.on)
                }
                .pickerStyle(.segmented)
                .labelsHidden()
            }

            StatusLine(status: model.status, openSettings: model.openPrivacySettings)
            VolumeSlider(volume: model.volume, set: model.set(position:))
            Divider()

            Toggle("Play MIDI IN on Synth B", isOn: Binding(get: { model.passesMIDIIn }, set: { model.set(passesMIDIIn: $0) }))
                .help("For a keyboard on the SC-D70\u{2019}s MIDI IN, while the unit takes its MIDI from USB.")
            if model.passesMIDIIn, model.passingWorks == false {
                Text("This needs the SC-D70 MIDI plug-in. Install it first.")
                    .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            Toggle("Open at login", isOn: Binding(get: { model.opensAtLogin }, set: { model.set(opensAtLogin: $0) }))
            if let problem = model.loginProblem {
                Text(problem).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            Button("Quit SC-D70 Monitor", action: model.quit).buttonStyle(.link)
        }
        .padding(14)
        .frame(width: 300)
        .onAppear(perform: model.refreshLogin)
    }
}

struct StatusLine: View {
    let status: Status
    let openSettings: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(text).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            if status == .waiting(.noPermission) {
                Button("Open Microphone settings", action: openSettings).buttonStyle(.link)
            }
        }
    }

    private var text: String {
        switch status {
        case .playing(let unitRate, let output, let outputRate):
            return "SC-D70 (\(kilohertz(unitRate))) \u{2192} \(output) (\(kilohertz(outputRate)))"
        case .waiting(.off): return "Off"
        case .waiting(.noPermission):
            return "macOS treats the SC-D70 as a microphone. Allow SC-D70 Monitor under Microphone to hear it."
        case .waiting(.noDriver): return "The SC-D70 sound device is missing. Install its driver first."
        case .waiting(.noPlugIn): return "Automatic needs the SC-D70 MIDI plug-in. Install it, or choose On."
        case .waiting(.midi): return "Waiting for MIDI"
        case .waiting(.unitOff): return "Waiting for the SC-D70 to be switched on"
        case .waiting(.noOutput): return "This Mac has no sound output"
        case .waiting(.wouldFeedBack(let name)):
            return "Paused: the Mac\u{2019}s output is \(name), which would feed back. Choose another output."
        case .failed(let why): return "Trying again. \(why)"
        }
    }

    private func kilohertz(_ rate: Double) -> String {
        (rate / 1000).formatted(.number.precision(.fractionLength(0...1))) + " kHz"
    }
}

struct VolumeSlider: View {
    let volume: Volume
    let set: (Double) -> Void
    /// Half the width of the slider's knob: its centre stops this far from each end.
    private let inset = 10.0

    var body: some View {
        VStack(spacing: 2) {
            HStack {
                Text("SC-D70 volume")
                Spacer()
                Text(volume.label).foregroundStyle(.secondary).monospacedDigit()
            }
            Slider(value: Binding(get: { volume.position }, set: set), in: 0...1)
                .labelsHidden()
                .accessibilityLabel("SC-D70 volume")
                .accessibilityValue(volume.label)
            GeometryReader { g in
                Button { set(Volume.unmodified) } label: {
                    VStack(spacing: 1) {
                        Rectangle().frame(width: 1, height: 5)
                        Text("0 dB").font(.caption2)
                    }
                    .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
                .fixedSize()
                .position(x: inset + (g.size.width - 2 * inset) * Volume.unmodified, y: g.size.height / 2)
            }
            .frame(height: 20)
        }
    }
}
