// Draws the app's icon and writes it as an .icns file: `swift App/icon.swift App/AppIcon.icns`.
// With a second path, also writes a picture with every size on light and dark.
import AppKit

func color(_ hex: Int, _ alpha: CGFloat = 1) -> NSColor {
    NSColor(srgbRed: CGFloat(hex >> 16 & 255) / 255, green: CGFloat(hex >> 8 & 255) / 255, blue: CGFloat(hex & 255) / 255,
            alpha: alpha)
}

func rounded(_ rect: NSRect, _ radius: CGFloat) -> NSBezierPath {
    NSBezierPath(roundedRect: rect, xRadius: radius, yRadius: radius)
}

func fill(_ path: NSBezierPath, _ top: Int, _ bottom: Int) {
    NSGradient(starting: color(bottom), ending: color(top))!.draw(in: path, angle: 90)
}

func shadow(_ blur: CGFloat, _ down: CGFloat, _ alpha: CGFloat, _ scale: CGFloat, _ path: NSBezierPath) {
    NSGraphicsContext.saveGraphicsState()
    let s = NSShadow()
    // Shadows ignore the drawing's scale.
    s.shadowBlurRadius = blur * scale
    s.shadowOffset = NSSize(width: 0, height: -down * scale)
    s.shadowColor = NSColor.black.withAlphaComponent(alpha)
    s.set()
    color(0x12383f).setFill()
    path.fill()
    NSGraphicsContext.restoreGraphicsState()
}

/// On a canvas of 1024 by 1024. Small sizes get a larger module with fewer details.
func draw(pixels: Int) {
    let small = pixels <= 64, scale = CGFloat(pixels) / 1024
    let plate = rounded(NSRect(x: 100, y: 100, width: 824, height: 824), 186)
    shadow(24, 10, 0.3, scale, plate)
    fill(plate, 0x2f7f86, 0x12383f)

    let module = small ? NSRect(x: 160, y: 312, width: 500, height: 400) : NSRect(x: 176, y: 344, width: 448, height: 336)
    shadow(30, 14, 0.4, scale, rounded(module, 40))
    fill(rounded(module, small ? 56 : 40), 0x44474e, 0x222428)

    // The display, with bars like the levels of a sound module's parts.
    let display = small ? module.insetBy(dx: 48, dy: 48)
        : NSRect(x: module.minX + 36, y: module.minY + 116, width: module.width - 72, height: 184)
    fill(rounded(display, small ? 28 : 20), 0xffb347, 0xf58a1f)
    let levels = small ? [3, 4, 2, 3] : [4, 5, 3, 4, 2, 4, 2, 3], rows = small ? 4 : 5
    let gap: CGFloat = small ? 20 : 9, area = display.insetBy(dx: small ? 36 : 24, dy: small ? 32 : 22)
    let width = (area.width - gap * CGFloat(levels.count - 1)) / CGFloat(levels.count)
    let height = (area.height - gap * CGFloat(rows - 1)) / CGFloat(rows)
    for (column, level) in levels.enumerated() {
        let x = area.minX + CGFloat(column) * (width + gap)
        if small {
            color(0x3b1c05).setFill()
            NSRect(x: x, y: area.minY, width: width, height: area.height * CGFloat(level) / CGFloat(rows)).fill()
            continue
        }
        for row in 0..<rows {
            color(0x3b1c05, row < level ? 1 : 0.1).setFill()
            rounded(NSRect(x: x, y: area.minY + CGFloat(row) * (height + gap), width: width, height: height), 5).fill()
        }
    }
    if !small {
        color(0x8d929b).setFill()
        for i in 0..<4 { rounded(NSRect(x: module.minX + 38 + CGFloat(i) * 58, y: module.minY + 44, width: 42, height: 30), 9).fill() }
        fill(NSBezierPath(ovalIn: NSRect(x: module.maxX - 106, y: module.minY + 25, width: 68, height: 68)), 0xd4d7dc, 0x7b8089)
    }

    color(0xffd9a0).setStroke()
    for radius in small ? [130, 230] as [CGFloat] : [110, 178, 246] {
        let arc = NSBezierPath()
        arc.appendArc(withCenter: NSPoint(x: small ? 616 : 600, y: 512), radius: radius, startAngle: -42, endAngle: 42)
        arc.lineWidth = small ? 54 : 34
        arc.lineCapStyle = .round
        arc.stroke()
    }
}

func bitmap(_ width: Int, _ height: Int, _ body: () -> Void) -> NSBitmapImageRep {
    let b = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: width, pixelsHigh: height, bitsPerSample: 8, samplesPerPixel: 4,
                             hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: b)
    body()
    NSGraphicsContext.restoreGraphicsState()
    return b
}

func icon(_ pixels: Int) -> NSBitmapImageRep {
    bitmap(pixels, pixels) {
        let t = NSAffineTransform()
        t.scale(by: CGFloat(pixels) / 1024)
        t.concat()
        draw(pixels: pixels)
    }
}

func write(_ b: NSBitmapImageRep, _ url: URL) throws { try b.representation(using: .png, properties: [:])!.write(to: url) }

let arguments = CommandLine.arguments
guard arguments.count > 1 else { fatalError("usage: swift App/icon.swift <AppIcon.icns> [<picture.png>]") }
let folder = FileManager.default.temporaryDirectory.appendingPathComponent("\(UUID().uuidString).iconset")
try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
for points in [16, 32, 128, 256, 512] {
    try write(icon(points), folder.appendingPathComponent("icon_\(points)x\(points).png"))
    try write(icon(points * 2), folder.appendingPathComponent("icon_\(points)x\(points)@2x.png"))
}
let pack = Process()
pack.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
pack.arguments = ["-c", "icns", "-o", arguments[1], folder.path]
try pack.run()
pack.waitUntilExit()
try FileManager.default.removeItem(at: folder)
guard pack.terminationStatus == 0 else { fatalError("iconutil failed") }

if arguments.count > 2 {
    let sizes = [512, 256, 128, 64, 32, 16]
    try write(bitmap(1160, 1100) {
        for (row, back) in [0xf2f2f4, 0x1e1e20].enumerated() {
            color(back).setFill()
            NSRect(x: 0, y: row * 550, width: 1160, height: 550).fill()
            var x = 20
            for s in sizes {
                icon(s).draw(in: NSRect(x: x, y: row * 550 + 20, width: s, height: s), from: .zero, operation: .sourceOver,
                             fraction: 1, respectFlipped: false, hints: nil)
                x += s + 20
            }
        }
    }, URL(fileURLWithPath: arguments[2]))
}
