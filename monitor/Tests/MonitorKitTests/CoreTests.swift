import CoreAudio
import MonitorCore
import XCTest

/// Two devices with their own clocks and a Monitor between them, in simulated time.
struct Simulation {
    var inputRate = 48000.0, outputRate = 48000.0
    var inputPPM = 0.0, outputPPM = 0.0
    var inputFrames = 256, outputFrames = 256
    var inputLag = 0.048, outputLead = 0.001
    var delay = 0.080
    var jitter = 0.0
    var gain: Float = 1
    var seconds = 10.0
    /// The input as a function of true time.
    var signal: (Double) -> Float = { Float(0.5 * sin(2 * .pi * 1000 * $0)) }
    /// Input blocks recorded in this span never arrive.
    var gap: Range<Double>?

    /// A stretch in which one device reports its times wrongly, though the sound itself is whole.
    var misreport: (span: Range<Double>, input: Double, output: Double)?

    /// Left channel, and the true time of its first frame.
    func run() -> (output: [Float], rate: Double, stats: MonitorStats) {
        let m = MonitorCreate(inputRate, outputRate, delay)!
        defer { MonitorDestroy(m) }
        MonitorSetGain(m, gain)
        let trueIn = inputRate * (1 + inputPPM * 1e-6), trueOut = outputRate * (1 + outputPPM * 1e-6)
        var random = SystemRandomNumberGenerator()
        func noise() -> Double { jitter == 0 ? 0 : Double.random(in: -jitter...jitter, using: &random) }
        var output: [Float] = []
        var inBlock = 0, outBlock = 0
        var input = [Float](repeating: 0, count: 2 * inputFrames)
        var out = [Float](repeating: 0, count: 2 * outputFrames)
        while true {
            let recorded = Double(inBlock * inputFrames) / trueIn
            let arrives = recorded + Double(inputFrames) / trueIn + inputLag
            let heard = Double(outBlock * outputFrames) / trueOut
            let asked = heard - Double(outputFrames) / trueOut - outputLead
            if heard > seconds { break }
            if arrives <= asked {
                inBlock += 1
                if let gap, gap.contains(recorded) { continue }
                for i in 0..<inputFrames {
                    let v = signal(recorded + Double(i) / trueIn)
                    input[2 * i] = v
                    input[2 * i + 1] = -v
                }
                let wrong = misreport.map { $0.span.contains(recorded) ? $0.input : 0 } ?? 0
                MonitorWrite(m, input, UInt32(inputFrames), recorded + noise() + wrong)
            } else {
                outBlock += 1
                let wrong = misreport.map { $0.span.contains(heard) ? $0.output : 0 } ?? 0
                MonitorRead(m, &out, UInt32(outputFrames), heard + noise() + wrong)
                for i in 0..<outputFrames { output.append(out[2 * i]) }
                if outBlock % 100 == 0 { XCTAssertEqual(out[0], -out[1], accuracy: 1e-6) }
            }
        }
        return (output, trueOut, MonitorGetStats(m))
    }
}

/// Fits a sine of a known frequency. Returns its amplitude, its delay and what is left over.
func fit(_ x: ArraySlice<Float>, rate: Double, frequency: Double)
    -> (amplitude: Double, delay: Double, noiseDB: Double) {
    var ss = 0.0, sc = 0.0, cc = 0.0, xs = 0.0, xc = 0.0
    for i in x.indices {
        let p = 2 * .pi * frequency * Double(i) / rate, s = sin(p), c = cos(p), v = Double(x[i])
        ss += s * s; sc += s * c; cc += c * c; xs += v * s; xc += v * c
    }
    let det = ss * cc - sc * sc
    let a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det
    var rest = 0.0
    for i in x.indices {
        let p = 2 * .pi * frequency * Double(i) / rate
        let e = Double(x[i]) - a * sin(p) - b * cos(p)
        rest += e * e
    }
    let amplitude = (a * a + b * b).squareRoot()
    let power = amplitude * amplitude / 2
    var delay = atan2(-b, a) / (2 * .pi * frequency)
    if delay < 0 { delay += 1 / frequency }
    return (amplitude, delay, 10 * log10(rest / Double(x.count) / power))
}

final class CoreTests: XCTestCase {
    /// The last seconds of a run, after it has settled.
    private func settled(_ s: Simulation, frequency: Double)
        -> (amplitude: Double, delay: Double, noiseDB: Double, stats: MonitorStats) {
        let r = s.run()
        let f = fit(r.output[(r.output.count - Int(3 * r.rate))...], rate: r.rate, frequency: frequency)
        return (f.amplitude, f.delay, f.noiseDB, r.stats)
    }

    func testUnityGainKeepsLevelAndIsCleanAtEveryRatePair() {
        for (i, o) in [(48000.0, 48000.0), (44100, 44100), (44100, 48000), (48000, 44100), (48000, 192000),
                       (44100, 96000)] {
            for frequency in [100.0, 1000, 15000] {
                var s = Simulation()
                s.inputRate = i; s.outputRate = o; s.inputPPM = 3; s.outputPPM = -20
                // Long enough for the lock to settle: the last microsecond of
                // easing into place would count as noise against a fixed tone.
                s.seconds = 25
                s.signal = { Float(0.5 * sin(2 * .pi * frequency * $0)) }
                let f = settled(s, frequency: frequency)
                let level = 20 * log10(f.amplitude / 0.5)
                XCTAssertEqual(level, 0, accuracy: 0.02, "\(i) to \(o) at \(frequency) Hz")
                XCTAssertLessThan(f.noiseDB, -85, "\(i) to \(o) at \(frequency) Hz")
                XCTAssertEqual(f.stats.underruns + f.stats.resyncs, 0)
            }
        }
    }

    func testDelayIsTheOneAskedFor() {
        var s = Simulation()
        s.outputPPM = 100
        s.delay = 0.0823
        s.signal = { Float(0.5 * sin(2 * .pi * 10 * $0)) }
        XCTAssertEqual(settled(s, frequency: 10).delay, 0.0823, accuracy: 0.0005)
    }

    func testLongRunWithDriftingJitteryClocksNeverSlips() {
        for ppm in [-300.0, 300] {
            var s = Simulation()
            s.inputPPM = ppm; s.outputPPM = -ppm; s.jitter = 20e-6; s.seconds = 120
            let r = s.run()
            XCTAssertEqual(r.stats.underruns + r.stats.resyncs, 0)
            XCTAssertLessThan(abs(r.stats.error), 60)
            // The place may wander by microseconds, but the sound stays clean.
            let window = Int(0.02 * r.rate)
            for w in stride(from: r.output.count / 2, to: r.output.count - window, by: 50 * window) {
                XCTAssertLessThan(fit(r.output[w..<w + window], rate: r.rate, frequency: 1000).noiseDB, -70)
            }
        }
    }

    func testGapGoesQuietAndComesBackWithoutClicks() {
        var s = Simulation()
        s.gap = 4..<5
        let r = s.run()
        let at = { (t: Double) in Int(t * r.rate) }
        XCTAssertTrue(r.output[at(4.3)..<at(4.9)].allSatisfy { $0 == 0 })
        XCTAssertLessThan(fit(r.output[at(7)..<at(9)], rate: r.rate, frequency: 1000).noiseDB, -85)
        // A 1 kHz sine at 0.5 moves at most 0.066 per frame. A click moves more.
        let step = zip(r.output, r.output.dropFirst()).map { abs($0 - $1) }.max()!
        XCTAssertLessThan(step, 0.075)
        XCTAssertGreaterThan(r.stats.underruns + r.stats.resyncs, 0)
    }

    /// The monitor once dropped out for a moment with real music, counting itself more than 5 ms out of
    /// place. The cause was not found, but a clock reading that is wrong only briefly must not do that.
    func testAWrongClockReadingDoesNotInterruptTheSound() {
        for by in [-0.012, -0.006, 0.006, 0.012] {
            for (input, output) in [(by, 0), (0, by)] {
                for length in [0.004, 0.030] {
                    var s = Simulation()
                    s.misreport = (4..<(4 + length), input, output)
                    let r = s.run()
                    let what = "input \(input), output \(output), for \(length) s"
                    XCTAssertEqual(r.stats.underruns + r.stats.resyncs, 0, what)
                    let steady = Int(3.5 * r.rate)..<Int(6 * r.rate)
                    var worst = -200.0
                    for w in stride(from: steady.lowerBound, to: steady.upperBound, by: 480) {
                        worst = max(worst, fit(r.output[w..<w + 480], rate: r.rate, frequency: 1000).noiseDB)
                    }
                    XCTAssertLessThan(worst, -60, what)
                }
            }
        }
    }

    func testAChangeThatLastsIsFollowed() {
        var s = Simulation()
        s.misreport = (4..<100, 0, 0.012)
        let r = s.run()
        XCTAssertEqual(r.stats.resyncs, 1)
        XCTAssertLessThan(abs(r.stats.error), 5)
    }

    func testStaysSilentUntilItHasEnoughInput() {
        var s = Simulation()
        s.gap = 0..<1
        let r = s.run()
        XCTAssertTrue(r.output[..<Int(1.0 * r.rate)].allSatisfy { $0 == 0 })
        XCTAssertEqual(r.stats.playing, 1)
    }

    func testBoostNeverClipsAndQuietSoundIsNotLimited() {
        var s = Simulation()
        s.gain = 4
        s.signal = { Float(0.9 * sin(2 * .pi * 1000 * $0)) }
        XCTAssertLessThanOrEqual(s.run().output.map(abs).max()!, 1)
        s.signal = { Float(0.1 * sin(2 * .pi * 1000 * $0)) }
        let f = settled(s, frequency: 1000)
        XCTAssertEqual(f.amplitude, 0.4, accuracy: 0.001)
        XCTAssertLessThan(f.noiseDB, -85)
    }

    func testZeroGainIsSilence() {
        var s = Simulation()
        s.gain = 0
        let r = s.run()
        XCTAssertTrue(r.output[Int(2 * r.rate)...].allSatisfy { $0 == 0 })
    }

    // MARK: IOProcs

    private func stamp(_ frame: Double, _ rate: Double) -> AudioTimeStamp {
        var t = AudioTimeStamp()
        t.mFlags = [.sampleTimeValid, .hostTimeValid]
        t.mSampleTime = frame
        t.mHostTime = AudioConvertNanosToHostTime(UInt64(1e9 * (100 + frame / rate)))
        return t
    }

    /// Runs both IOProcs with a constant 0.25 left, -0.5 right, and returns the last output block.
    private func play(streams: [Int], left: UInt32, right: UInt32) -> [[Float]] {
        let m = MonitorCreate(48000, 48000, 0.05)!
        defer { MonitorDestroy(m) }
        MonitorSetOutputChannels(m, left, right)
        var result: [[Float]] = []
        let input = AudioBufferList.allocate(maximumBuffers: 1)
        let output = AudioBufferList.allocate(maximumBuffers: streams.count)
        defer { free(input.unsafeMutablePointer); free(output.unsafeMutablePointer) }
        let n = 256
        let inData = UnsafeMutablePointer<Float>.allocate(capacity: 2 * n)
        for i in 0..<n { inData[2 * i] = 0.25; inData[2 * i + 1] = -0.5 }
        input[0] = AudioBuffer(mNumberChannels: 2, mDataByteSize: UInt32(8 * n), mData: inData)
        for (i, c) in streams.enumerated() {
            let p = UnsafeMutablePointer<Float>.allocate(capacity: c * n)
            output[i] = AudioBuffer(mNumberChannels: UInt32(c), mDataByteSize: UInt32(4 * c * n), mData: p)
        }
        defer { inData.deallocate(); output.forEach { $0.mData?.deallocate() } }
        for block in 0..<200 {
            var t = stamp(Double(block * n), 48000), o = stamp(Double((block + 1) * n), 48000)
            var none = AudioTimeStamp()
            for b in output { memset(b.mData, 0, Int(b.mDataByteSize)) }
            _ = MonitorInputProc(1, &none, input.unsafePointer, &t, output.unsafeMutablePointer, &none, UnsafeMutableRawPointer(m))
            _ = MonitorOutputProc(2, &none, input.unsafePointer, &none, output.unsafeMutablePointer, &o, UnsafeMutableRawPointer(m))
        }
        for b in output {
            let p = b.mData!.assumingMemoryBound(to: Float.self)
            result.append((0..<Int(b.mNumberChannels)).map { p[(n - 1) * Int(b.mNumberChannels) + $0] })
        }
        return result
    }

    private func check(_ got: [[Float]], _ want: [[Float]], line: UInt = #line) {
        XCTAssertEqual(got.map(\.count), want.map(\.count), line: line)
        for (g, w) in zip(got.joined(), want.joined()) { XCTAssertEqual(g, w, accuracy: 1e-4, line: line) }
    }

    func testOutputChannels() {
        check(play(streams: [2], left: 1, right: 2), [[0.25, -0.5]])
        check(play(streams: [1, 1], left: 1, right: 2), [[0.25], [-0.5]])
        check(play(streams: [2, 4], left: 3, right: 5), [[0, 0], [0.25, 0, -0.5, 0]])
        check(play(streams: [1], left: 1, right: 1), [[-0.125]])
    }

    /// Automatic must hear music that the slider has silenced.
    func testInputPeakIgnoresTheVolume() {
        let m = MonitorCreate(48000, 48000, 0.08)!
        defer { MonitorDestroy(m) }
        MonitorSetGain(m, 0)
        var block = [Float](repeating: 0, count: 512)
        block[100] = 0.125
        block[301] = -0.25
        MonitorWrite(m, block, 256, 1)
        XCTAssertEqual(MonitorTakeInputPeak(m), 0.25)
        XCTAssertEqual(MonitorTakeInputPeak(m), 0)
        XCTAssertEqual(MonitorTakePeak(m), 0)
    }
}
