import CoreAudio
import Foundation
import IOKit

/// Reads and watches sound devices. Changes nothing but this program's own buffer sizes.
enum Hardware {
    static let system = AudioObjectID(kAudioObjectSystemObject)

    static func address(_ selector: AudioObjectPropertySelector,
                        _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal)
        -> AudioObjectPropertyAddress {
        AudioObjectPropertyAddress(mSelector: selector, mScope: scope, mElement: kAudioObjectPropertyElementMain)
    }

    private static func read<T>(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector,
                                _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal,
                                into value: inout T) -> Bool {
        var a = address(selector, scope)
        var size = UInt32(MemoryLayout<T>.size)
        return withUnsafeMutablePointer(to: &value) {
            AudioObjectGetPropertyData(object, &a, 0, nil, &size, $0)
        } == noErr
    }

    private static func string(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector) -> String? {
        var value: Unmanaged<CFString>?
        return read(object, selector, into: &value) ? value?.takeRetainedValue() as String? : nil
    }

    private static func number(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector,
                               _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> UInt32 {
        var value: UInt32 = 0
        return read(object, selector, scope, into: &value) ? value : 0
    }

    static func defaultOutput() -> AudioObjectID? {
        let id = number(system, kAudioHardwarePropertyDefaultOutputDevice)
        return id == kAudioObjectUnknown ? nil : id
    }

    static func find(uid: String) -> AudioObjectID? {
        var a = address(kAudioHardwarePropertyTranslateUIDToDevice)
        var name = uid as CFString
        var id = AudioObjectID(kAudioObjectUnknown)
        var size = UInt32(MemoryLayout<AudioObjectID>.size)
        let status = withUnsafePointer(to: &name) {
            AudioObjectGetPropertyData(system, &a, UInt32(MemoryLayout<CFString>.size), $0, &size, &id)
        }
        return status == noErr && id != kAudioObjectUnknown ? id : nil
    }

    static func device(_ id: AudioObjectID) -> Device? {
        var rate = 0.0
        guard let uid = string(id, kAudioDevicePropertyDeviceUID),
              read(id, kAudioDevicePropertyNominalSampleRate, into: &rate), rate > 0 else { return nil }
        var d = Device(id: id, uid: uid, name: string(id, kAudioObjectPropertyName) ?? uid, rate: rate)
        var members: Unmanaged<CFArray>?
        if read(id, kAudioAggregateDevicePropertyFullSubDeviceList, into: &members) {
            d.members = members?.takeRetainedValue() as? [String] ?? []
        }
        var stereo: (UInt32, UInt32) = (1, 2)
        if read(id, kAudioDevicePropertyPreferredChannelsForStereo, kAudioObjectPropertyScopeOutput, into: &stereo) {
            d.stereo = [max(1, stereo.0), max(1, stereo.1)]
        }
        if outputChannels(id) == 1 { d.stereo = [1, 1] }
        d.inputSafety = number(id, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeInput)
        d.outputSafety = number(id, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput)
        return d
    }

    private static func outputChannels(_ id: AudioObjectID) -> UInt32 {
        var a = address(kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeOutput)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(id, &a, 0, nil, &size) == noErr, size > 0 else { return 0 }
        let raw = UnsafeMutableRawPointer.allocate(byteCount: Int(size), alignment: 16)
        defer { raw.deallocate() }
        guard AudioObjectGetPropertyData(id, &a, 0, nil, &size, raw) == noErr else { return 0 }
        let list = UnsafeMutableAudioBufferListPointer(raw.assumingMemoryBound(to: AudioBufferList.self))
        return list.reduce(0) { $0 + $1.mNumberChannels }
    }

    /// Asks for about `seconds` per buffer, for this program only. Returns what it got.
    static func setBuffer(_ d: Device, seconds: Double) -> UInt32 {
        var range = AudioValueRange()
        var frames = UInt32((d.rate * seconds / 64).rounded()) * 64
        if read(d.id, kAudioDevicePropertyBufferFrameSizeRange, into: &range) {
            frames = UInt32(min(range.mMaximum, max(range.mMinimum, Double(frames))))
        }
        var a = address(kAudioDevicePropertyBufferFrameSize)
        AudioObjectSetPropertyData(d.id, &a, 0, nil, UInt32(MemoryLayout<UInt32>.size), &frames)
        return number(d.id, kAudioDevicePropertyBufferFrameSize)
    }

    /// Whether the SC-D70 is on the USB bus. Its sound device stays listed while it is off.
    static func unitPowered() -> Bool {
        guard let match = IOServiceMatching("IOUSBHostDevice") as NSMutableDictionary? else { return false }
        match["idVendor"] = 0x0582
        match["idProduct"] = 0x000C
        let service = IOServiceGetMatchingService(kIOMainPortDefault, match)
        guard service != 0 else { return false }
        IOObjectRelease(service)
        return true
    }
}
