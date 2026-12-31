import AVFoundation
import CoreAudio
import Foundation
import MonitorCore

public enum Status: Equatable {
    case waiting(Waiting)
    case playing(unitRate: Double, output: String, outputRate: Double)
    case failed(String)
}

/// Plays the SC-D70 on the Mac's current output: always when On, and while it is in use when Automatic.
public final class Engine {
    /// Called on the main queue after every change.
    public var onStatus: ((Status) -> Void)?
    /// For tests: called on the engine's queue when MIDI arrives, with whether it plays already. Set it before the mode.
    public var onSignal: ((Bool) -> Void)?
    /// Called on the main queue, again and again, while this program needs MIDI, has lost its connection to it and
    /// plays nothing. Only a new program gets it back. Set it before the mode.
    public var onMIDILost: (() -> Void)?
    /// Called on the main queue with whether MIDI In goes on to Synth B, while that is wanted and when it ends.
    /// Set it before `set(passing:)`.
    public var onPassing: ((Bool) -> Void)?
    /// For tests. Set it before the mode.
    var midiAccess = MIDIAccess()

    let queue = DispatchQueue(label: "io.github.stratusfear.sc-d70-monitor.engine")
    /// Takes macOS's announcements, and does nothing else. macOS holds the device while it waits here, and
    /// the engine may be waiting for that device: on one queue, both would wait forever.
    let notices = DispatchQueue(label: "io.github.stratusfear.sc-d70-monitor.notices")
    private var control: Control
    /// Until the first look, assume that the plug-in is there.
    private var hasPlugIn = true
    private var looking = false
    private var passing = false
    private var volume = Volume()
    private var pair: Pair?
    private var status = Status.waiting(.off)
    private var timer: DispatchSourceTimer?
    private var pending: DispatchWorkItem?
    private var watched: [(AudioObjectID, AudioObjectPropertySelector)] = []
    private lazy var midi = MIDIWatch(target: queue, access: midiAccess, onSignal: { [weak self] in
        guard let self, control.signal(at: Self.now()) else { return }
        onSignal?(pair != nil)
        if pair == nil { check() }
    }, onPlugIn: { [weak self] found in
        guard let self else { return }
        looking = false
        if found == .lost {
            if control.mode == .automatic || passing, control.mayReopen(playing: pair != nil, at: Self.now()) {
                DispatchQueue.main.async { self.onMIDILost?() }
            }
            return
        }
        let isThere = found == .there
        guard isThere != hasPlugIn else { return }
        hasPlugIn = isThere
        check()
    }, onPassing: { [weak self] works in
        guard let self else { return }
        DispatchQueue.main.async { self.onPassing?(works) }
    })
    private(set) lazy var listener: AudioObjectPropertyListenerBlock = { [weak self] _, _ in
        guard let self else { return }
        queue.async { self.checkSoon() }
    }

    /// `outputUID` replaces the Mac's current output, for tests.
    private let outputUID: String?

    /// `idleLimit` is how long Automatic goes on without MIDI and sound, in seconds.
    public init(outputUID: String? = nil, idleLimit: Double = 300) {
        self.outputUID = outputUID
        control = Control(limit: idleLimit)
    }

    /// Seconds that the Mac has been awake, so that sleep does not count as idle time.
    private static func now() -> Double { Double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)) / 1e9 }

    public func set(mode: Mode) {
        queue.async { [self] in
            control.choose(mode, playing: pair != nil, at: Self.now())
            if mode == .automatic { midi.start() } else { midi.stop() }
            setTimer()
            check()
        }
    }

    /// Has the Mac send what arrives at the unit's MIDI IN to its Synth B, in every mode.
    public func set(passing: Bool) {
        queue.async { [self] in
            guard passing != self.passing else { return }
            self.passing = passing
            // The messages that release held notes would start Automatic. If it is idle, nothing sounds anyway.
            midi.set(passing: passing, silence: control.mode != .automatic || control.inUse(at: Self.now()))
            setTimer()
        }
    }

    private func setTimer() {
        timer?.cancel()
        timer = nil
        guard control.mode != .off || passing else { return }
        // Catches the unit's power, which sends no notice, and anything missed.
        let t = DispatchSource.makeTimerSource(queue: queue)
        t.schedule(deadline: .now() + 2, repeating: 2)
        t.setEventHandler { [weak self] in self?.check() }
        t.resume()
        timer = t
    }

    public func set(volume: Volume) {
        queue.async { [self] in
            self.volume = volume
            if let pair { MonitorSetGain(pair.monitor, volume.gain) }
        }
    }

    public func stats() -> MonitorStats? {
        queue.sync { pair.map { MonitorGetStats($0.monitor) } }
    }

    /// The loudest sample played since the last call.
    public func takePeak() -> Float {
        queue.sync { pair.map { MonitorTakePeak($0.monitor) } ?? 0 }
    }

    /// Stops the sound before the program ends. Does not wait long: a stuck engine must not keep the app open.
    public func shutDown() {
        let done = DispatchSemaphore(value: 0)
        queue.async { [self] in
            control.choose(.off, playing: false, at: 0)
            timer?.cancel()
            midi.stop()
            if passing { midi.set(passing: false, silence: true) }
            pair?.stop()
            pair = nil
            midi.finish { done.signal() }
        }
        _ = done.wait(timeout: .now() + 2)
    }

    // MARK: On the queue

    /// Devices report changes in bursts. Look once they settle.
    private func checkSoon() {
        pending?.cancel()
        let work = DispatchWorkItem { [weak self] in self?.check() }
        pending = work
        queue.asyncAfter(deadline: .now() + 0.15, execute: work)
    }

    private func check() {
        let now = Self.now()
        if let pair { control.input(peak: MonitorTakeInputPeak(pair.monitor), at: now) }
        if control.mode == .automatic || passing, !looking {
            looking = true
            midi.look()
        }
        let output = outputUID.map(Hardware.find) ?? Hardware.defaultOutput()
        let unit = Hardware.find(uid: Device.unitUID)
        watch(unit: unit, output: output)
        let decision = Decision.make(mode: control.mode, inUse: control.inUse(at: now), hasPlugIn: hasPlugIn,
                                     allowed: AVCaptureDevice.authorizationStatus(for: .audio) == .authorized,
                                     unitPowered: Hardware.unitPowered(),
                                     unit: unit.flatMap(Hardware.device), output: output.flatMap(Hardware.device))
        switch decision {
        case .wait(let reason):
            pair?.stop()
            pair = nil
            report(.waiting(reason))
        case .play(let from, let to):
            if let pair, pair.from == from, pair.to == to, pair.isMoving() { return }
            pair?.stop()
            pair = nil
            do {
                pair = try Pair(from: from, to: to, volume: volume)
                report(.playing(unitRate: from.rate, output: to.name, outputRate: to.rate))
            } catch {
                report(.failed("\(error)"))
            }
        }
    }

    private func report(_ new: Status) {
        guard new != status else { return }
        status = new
        DispatchQueue.main.async { [weak self] in self?.onStatus?(new) }
    }

    private func watch(unit: AudioObjectID?, output: AudioObjectID?) {
        var wanted: [(AudioObjectID, AudioObjectPropertySelector)] = [
            (Hardware.system, kAudioHardwarePropertyDefaultOutputDevice),
            (Hardware.system, kAudioHardwarePropertyDevices),
        ]
        for id in [unit, output].compactMap({ $0 }) {
            wanted += [(id, kAudioDevicePropertyNominalSampleRate), (id, kAudioDevicePropertyDeviceIsAlive),
                       (id, kAudioAggregateDevicePropertyFullSubDeviceList)]
        }
        guard !wanted.elementsEqual(watched, by: ==) else { return }
        for (id, selector) in watched {
            var a = Hardware.address(selector)
            AudioObjectRemovePropertyListenerBlock(id, &a, notices, listener)
        }
        for (id, selector) in wanted {
            var a = Hardware.address(selector)
            AudioObjectAddPropertyListenerBlock(id, &a, notices, listener)
        }
        watched = wanted
    }
}

struct AudioError: Error, CustomStringConvertible {
    let step: String, status: OSStatus
    var description: String { "\(step) failed (\(status))" }
}

/// The two devices, running.
private final class Pair {
    /// As they were found. Their buffer sizes are set later and kept apart, so that they compare equal.
    let from: Device, to: Device
    let monitor: OpaquePointer
    private var inputProc: AudioDeviceIOProcID?
    private var outputProc: AudioDeviceIOProcID?
    private var lastRead: UInt64 = 0, lastWritten: UInt64 = 0, lastCheck = Date()

    init(from: Device, to: Device, volume: Volume) throws {
        self.from = from
        self.to = to
        var source = from, sink = to
        source.bufferFrames = Hardware.setBuffer(from, seconds: 256 / 48000)
        sink.bufferFrames = Hardware.setBuffer(to, seconds: 256 / 48000)
        guard let monitor = MonitorCreate(from.rate, to.rate, pairDelay(from: source, to: sink)) else {
            throw AudioError(step: "Preparing", status: OSStatus(kAudioHardwareUnspecifiedError))
        }
        self.monitor = monitor
        MonitorSetGain(monitor, volume.gain)
        MonitorSetOutputChannels(monitor, to.stereo[0], to.stereo[1])
        do {
            let client = UnsafeMutableRawPointer(monitor)
            try check("Opening the SC-D70", AudioDeviceCreateIOProcID(from.id, MonitorInputProc, client, &inputProc))
            try check("Opening \(to.name)", AudioDeviceCreateIOProcID(to.id, MonitorOutputProc, client, &outputProc))
            MonitorSkipStreams(from.id, inputProc!, kAudioObjectPropertyScopeOutput)
            MonitorSkipStreams(to.id, outputProc!, kAudioObjectPropertyScopeInput)
            try check("Starting the SC-D70", AudioDeviceStart(from.id, inputProc))
            try check("Starting \(to.name)", AudioDeviceStart(to.id, outputProc))
        } catch {
            stop()
            throw error
        }
    }

    private func check(_ step: String, _ status: OSStatus) throws {
        if status != noErr { throw AudioError(step: step, status: status) }
    }

    /// False when a device has stopped calling. Give a new pair, and one after sleep, time to start.
    func isMoving() -> Bool {
        guard Date().timeIntervalSince(lastCheck) > 1.5 else { return true }
        let s = MonitorGetStats(monitor)
        let moving = s.framesRead != lastRead && s.framesWritten != lastWritten
        (lastRead, lastWritten, lastCheck) = (s.framesRead, s.framesWritten, Date())
        return moving
    }

    func stop() {
        for (id, proc) in [(to.id, outputProc), (from.id, inputProc)] {
            guard let proc else { continue }
            AudioDeviceStop(id, proc)
            AudioDeviceDestroyIOProcID(id, proc)
        }
        (inputProc, outputProc) = (nil, nil)
        // A last call may still be running on an audio thread.
        let monitor = monitor
        DispatchQueue.global().asyncAfter(deadline: .now() + 1) { MonitorDestroy(monitor) }
    }
}
