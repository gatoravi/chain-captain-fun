// Render text "cards" for the Parrot app with CoreText, so every script shapes correctly
// (Devanagari conjuncts, Japanese, Chinese, accents, pinyin tone marks).
// Usage: swift render_cards.swift jobs.json
// jobs.json: [{"out": "x.pgm", "width": 232, "blocks": [{"text": "...", "font": "PostScriptName", "size": 26, "gap": 6}]}]
// Each job becomes an 8-bit grayscale PGM (white text on black = coverage), centred, cropped to the text height.
import CoreGraphics
import CoreText
import Foundation

struct Block: Decodable { let text: String; let font: String; let size: Double; let gap: Double? }
struct Job: Decodable { let out: String; let width: Int; let blocks: [Block] }

let jobs = try JSONDecoder().decode([Job].self, from: Data(contentsOf: URL(fileURLWithPath: CommandLine.arguments[1])))
let gray = CGColorSpaceCreateDeviceGray()

for job in jobs {
    let w = job.width, maxH = 800
    guard let ctx = CGContext(data: nil, width: w, height: maxH, bitsPerComponent: 8, bytesPerRow: w,
                              space: gray, bitmapInfo: CGImageAlphaInfo.none.rawValue) else { fatalError("context") }
    ctx.setFillColor(gray: 0, alpha: 1)
    ctx.fill(CGRect(x: 0, y: 0, width: w, height: maxH))
    var y = 0.0  // distance from the top
    for b in job.blocks {
        let font = CTFontCreateWithName(b.font as CFString, CGFloat(b.size), nil)
        var align = CTTextAlignment.center
        let para = withUnsafeBytes(of: &align) { p in
            CTParagraphStyleCreate([CTParagraphStyleSetting(spec: .alignment, valueSize: p.count, value: p.baseAddress!)], 1)
        }
        let attrs: [NSAttributedString.Key: Any] = [
            NSAttributedString.Key(kCTFontAttributeName as String): font,
            NSAttributedString.Key(kCTForegroundColorAttributeName as String): CGColor(gray: 1, alpha: 1),
            NSAttributedString.Key(kCTParagraphStyleAttributeName as String): para,
        ]
        let setter = CTFramesetterCreateWithAttributedString(NSAttributedString(string: b.text, attributes: attrs))
        let size = CTFramesetterSuggestFrameSizeWithConstraints(setter, CFRange(location: 0, length: 0), nil,
                                                                CGSize(width: Double(w), height: 10000), nil)
        let h = ceil(size.height)
        let rect = CGRect(x: 0, y: Double(maxH) - y - h, width: Double(w), height: h)
        CTFrameDraw(CTFramesetterCreateFrame(setter, CFRange(location: 0, length: 0), CGPath(rect: rect, transform: nil), nil), ctx)
        y += h + (b.gap ?? 4)
    }
    let px = ctx.data!.assumingMemoryBound(to: UInt8.self)  // row 0 = top
    var last = min(Int(ceil(y)), maxH) - 1
    while last > 0 && (0..<w).allSatisfy({ px[last * w + $0] == 0 }) { last -= 1 }
    let h = last + 1
    var out = Data("P5\n\(w) \(h)\n255\n".utf8)
    out.append(UnsafeBufferPointer(start: px, count: w * h))
    try out.write(to: URL(fileURLWithPath: job.out))
}
print("rendered \(jobs.count) cards")
