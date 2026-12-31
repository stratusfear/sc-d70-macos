import Foundation

let arguments = CommandLine.arguments
if let i = arguments.firstIndex(of: "--headless") {
    runHeadless(Array(arguments[(i + 1)...]))
} else if let i = arguments.firstIndex(of: "--snapshot"), arguments.indices.contains(i + 1) {
    MainActor.assumeIsolated { snapshot(to: arguments[i + 1]) }
} else {
    MonitorApp.main()
}
