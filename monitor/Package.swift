// swift-tools-version:5.9
import PackageDescription

let package = Package(
    name: "monitor",
    platforms: [.macOS(.v13)],
    targets: [
        .target(name: "MonitorCore", cSettings: [.unsafeFlags(["-O2", "-Wall", "-Wextra", "-Werror"])]),
        .target(name: "MonitorKit", dependencies: ["MonitorCore"]),
        .executableTarget(name: "sc-d70-monitor", dependencies: ["MonitorKit"]),
        .testTarget(name: "MonitorKitTests", dependencies: ["MonitorKit", "MonitorCore"]),
    ]
)
