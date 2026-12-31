import Foundation
import MonitorKit
import SwiftUI

/// For tests: `--headless [seconds] [--output <device UID>] [--volume <0 to 1>] [--automatic] [--idle <seconds>]
/// [--midi-in]`
/// prints what the monitor does. With `--automatic` that includes how long the first sound took after MIDI arrived.
func runHeadless(_ arguments: [String]) -> Never {
    func option(_ name: String) -> String? {
        arguments.firstIndex(of: name).flatMap { arguments.indices.contains($0 + 1) ? arguments[$0 + 1] : nil }
    }
    setvbuf(stdout, nil, _IOLBF, 0)
    let seconds = arguments.first.flatMap(Int.init) ?? 10
    let start = Date()
    let engine = Engine(outputUID: option("--output"), idleLimit: option("--idle").flatMap(Double.init) ?? 300)
    func log(_ text: String) { print(String(format: "%7.2f  ", Date().timeIntervalSince(start)) + text) }
    engine.onStatus = { log("\($0)") }
    if arguments.contains("--midi-in") {
        var last: Bool?
        engine.onPassing = { works in
            if works != last { log(works ? "MIDI In goes to Synth B" : "MIDI In does not go to Synth B") }
            last = works
        }
        engine.set(passing: true)
    }
    if let v = option("--volume").flatMap(Double.init) { engine.set(volume: Volume(position: v)) }
    if arguments.contains("--automatic") {
        engine.onSignal = { isPlaying in
            let arrived = Date()
            guard !isPlaying else { return }
            log("MIDI")
            DispatchQueue.global().async {
                while engine.stats()?.playing != 1 {
                    if Date().timeIntervalSince(arrived) > 5 { return log("no sound within 5 s") }
                    usleep(500)
                }
                log(String(format: "sound can play %.0f ms after the signal", Date().timeIntervalSince(arrived) * 1000))
            }
        }
        engine.onMIDILost = { log("lost the connection to MIDI; the app would reopen itself") }
        engine.set(mode: .automatic)
    } else if !arguments.contains("--midi-in") {
        engine.set(mode: .on)
    }
    let timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { _ in
        if let s = engine.stats() {
            log(String(format: "in %llu out %llu, underruns %llu, resyncs %llu, off by %.2f frames, speed %+.1f ppm, peak %.1f dBFS",
                       s.framesWritten, s.framesRead, s.underruns, s.resyncs, s.error, (s.speed - 1) * 1e6,
                       20 * log10(max(1e-9, Double(engine.takePeak())))))
        }
        if Date().timeIntervalSince(start) >= Double(seconds) {
            engine.shutDown()
            exit(0)
        }
    }
    withExtendedLifetime(timer) { RunLoop.main.run() }
    exit(0)
}

/// For checking the panel's looks: `--snapshot <file.png>` draws it in several states.
@MainActor func snapshot(to path: String) {
    _ = NSApplication.shared
    let settings = UserDefaults(suiteName: "io.github.stratusfear.sc-d70-monitor.snapshot")!
    settings.set(Mode.automatic.rawValue, forKey: "mode")
    let states: [(Status, Double)] = [
        (.playing(unitRate: 44100, output: "External DAC", outputRate: 48000), Volume.unmodified),
        (.waiting(.noPermission), 1), (.waiting(.wouldFeedBack("SC-D70")), 0), (.waiting(.unitOff), 0.5),
        (.waiting(.midi), Volume.unmodified), (.waiting(.noPlugIn), Volume.unmodified),
    ]
    let view = NSHostingView(rootView: VStack(alignment: .leading, spacing: 16) {
        ForEach(states.indices, id: \.self) { i in
            StatusLine(status: states[i].0) {}
            VolumeSlider(volume: Volume(position: states[i].1)) { _ in }
        }
        Divider()
        Panel(model: Model(settings: settings))
    }
    .frame(width: 300).padding().background(Color(nsColor: .windowBackgroundColor)))
    let window = NSWindow(contentRect: NSRect(origin: .zero, size: view.fittingSize), styleMask: .borderless,
                          backing: .buffered, defer: false)
    window.contentView = view
    view.layoutSubtreeIfNeeded()
    let image = view.bitmapImageRepForCachingDisplay(in: view.bounds)!
    view.cacheDisplay(in: view.bounds, to: image)
    try? image.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: path))
}
