// Draws the app icon: swift icon.swift out.iconset
import AppKit
let dir = CommandLine.arguments[1]
for base in [16, 32, 128, 256, 512] { for scale in [1, 2] {
    let px = base * scale, s = CGFloat(px) / 1024
    let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: px, pixelsHigh: px, bitsPerSample: 8, samplesPerPixel: 4,
        hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
    func disc(_ x: CGFloat, _ y: CGFloat, _ r: CGFloat, _ c: NSColor) {
        c.setFill(); NSBezierPath(ovalIn: NSRect(x: (x-r)*s, y: (y-r)*s, width: 2*r*s, height: 2*r*s)).fill()
    }
    let body = NSBezierPath(roundedRect: NSRect(x: 100*s, y: 100*s, width: 824*s, height: 824*s), xRadius: 185*s, yRadius: 185*s)
    NSGradient(starting: NSColor(red: 0.07, green: 0.36, blue: 0.46, alpha: 1),
               ending: NSColor(red: 0.13, green: 0.62, blue: 0.66, alpha: 1))!.draw(in: body, angle: 90)
    let dark = NSColor(red: 0.04, green: 0.16, blue: 0.22, alpha: 1), light = NSColor(white: 0.96, alpha: 1)
    disc(512, 430, 235, light); disc(512, 430, 190, dark); disc(512, 430, 80, light)
    disc(512, 775, 85, light); disc(512, 775, 50, dark)
    try! rep.representation(using: .png, properties: [:])!
        .write(to: URL(fileURLWithPath: "\(dir)/icon_\(base)x\(base)\(scale == 2 ? "@2x" : "").png"))
} }
