// swift-tools-version:5.9
import PackageDescription

let package = Package(
    name: "usb-descriptor-dump",
    platforms: [.macOS(.v13)],
    targets: [
        .target(name: "DescriptorParser"),
        .target(name: "USBSupport", dependencies: ["DescriptorParser"]),
        .executableTarget(name: "usb-descriptor-dump", dependencies: ["DescriptorParser", "USBSupport"]),
        .executableTarget(name: "usb-configure", dependencies: ["DescriptorParser", "USBSupport"]),
        .executableTarget(name: "sc-d70-note", dependencies: ["DescriptorParser", "USBSupport"]),
        .executableTarget(name: "sc-d70-midi-test", dependencies: ["DescriptorParser", "USBSupport"]),
        .executableTarget(name: "sc-d70-bridge", dependencies: ["DescriptorParser", "USBSupport"]),
        .executableTarget(name: "sc-d70-audio-test", dependencies: ["DescriptorParser", "USBSupport"]),
        .testTarget(name: "DescriptorParserTests", dependencies: ["DescriptorParser"]),
    ]
)
