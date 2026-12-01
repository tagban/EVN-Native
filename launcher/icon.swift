// The launcher's icon, drawn here (original art: no game graphics): deep space, the glowing limb of a
// planet, "EV" over "NOVA" in brushed silver, and "NATIVE" small on the planet. Writes a 1024 x 1024
// PNG.
//   swift launcher/icon.swift <out.png>
import AppKit
import CoreGraphics

let size = 1024
let out = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "icon.png"
let cs = CGColorSpaceCreateDeviceRGB()
let ctx = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
let S = CGFloat(size)

func color(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> CGColor { CGColor(colorSpace: cs, components: [r, g, b, a])! }

// the rounded square macOS icons sit in (824 of 1024, centred)
let inset: CGFloat = 100
let tile = CGRect(x: inset, y: inset, width: S - 2 * inset, height: S - 2 * inset)
let tilePath = CGPath(roundedRect: tile, cornerWidth: 185, cornerHeight: 185, transform: nil)

// shadow under the tile
ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -14), blur: 28, color: color(0, 0, 0, 0.55))
ctx.addPath(tilePath)
ctx.setFillColor(color(0.02, 0.02, 0.05))
ctx.fillPath()
ctx.restoreGState()

ctx.saveGState()
ctx.addPath(tilePath)
ctx.clip()

// space: near black at the top to deep blue
let space = CGGradient(colorsSpace: cs, colors: [color(0.01, 0.01, 0.04), color(0.03, 0.05, 0.16), color(0.08, 0.04, 0.10)] as CFArray,
                       locations: [0, 0.6, 1])!
ctx.drawLinearGradient(space, start: CGPoint(x: 0, y: S), end: CGPoint(x: 0, y: inset), options: [])

// stars, scattered the same way every time
var seed: UInt64 = 0x5EED_EF00
func rnd() -> CGFloat {
    seed = seed &* 6364136223846793005 &+ 1442695040888963407
    return CGFloat((seed >> 33) & 0xFFFFFF) / CGFloat(0xFFFFFF)
}
for _ in 0..<220 {
    let x = inset + rnd() * tile.width, y = inset + rnd() * tile.height
    let r = 0.8 + rnd() * rnd() * 3.2
    let a = 0.35 + rnd() * 0.65
    ctx.setFillColor(color(0.85 + 0.15 * rnd(), 0.9, 1, a))
    ctx.fillEllipse(in: CGRect(x: x - r, y: y - r, width: 2 * r, height: 2 * r))
}

// the planet: a huge disc below the tile, its limb glowing orange
let pc = CGPoint(x: S * 0.5, y: -S * 0.70)
let pr = S * 0.98
ctx.saveGState()
ctx.addEllipse(in: CGRect(x: pc.x - pr, y: pc.y - pr, width: 2 * pr, height: 2 * pr))
ctx.clip()
let surface = CGGradient(colorsSpace: cs, colors: [color(0.10, 0.02, 0.01), color(0.45, 0.08, 0.02), color(0.95, 0.42, 0.08), color(1, 0.85, 0.45)] as CFArray,
                         locations: [0, 0.80, 0.965, 1])!
ctx.drawRadialGradient(surface, startCenter: pc, startRadius: 0, endCenter: pc, endRadius: pr, options: [])
ctx.restoreGState()
// its atmosphere: a soft glow beyond the limb
let glow = CGGradient(colorsSpace: cs, colors: [color(1, 0.55, 0.15, 0.55), color(1, 0.3, 0.05, 0)] as CFArray, locations: [0, 1])!
ctx.drawRadialGradient(glow, startCenter: pc, startRadius: pr, endCenter: pc, endRadius: pr + 70, options: [])

// a string's outline, centred across the icon with its lowest point at `bottom`
func textPath(_ str: String, _ font: NSFont, kern: CGFloat, bottom: CGFloat) -> CGPath {
    let line = CTLineCreateWithAttributedString(NSAttributedString(string: str, attributes: [.font: font, .kern: kern]))
    let path = CGMutablePath()
    for run in CTLineGetGlyphRuns(line) as! [CTRun] {
        let n = CTRunGetGlyphCount(run)
        var gs = [CGGlyph](repeating: 0, count: n)
        var ps = [CGPoint](repeating: .zero, count: n)
        CTRunGetGlyphs(run, CFRange(location: 0, length: n), &gs)
        CTRunGetPositions(run, CFRange(location: 0, length: n), &ps)
        let f = unsafeBitCast(CFDictionaryGetValue(CTRunGetAttributes(run), Unmanaged.passUnretained(kCTFontAttributeName).toOpaque()), to: CTFont.self)
        for i in 0..<n {
            if let p = CTFontCreatePathForGlyph(f, gs[i], nil) {
                path.addPath(p, transform: CGAffineTransform(translationX: ps[i].x, y: ps[i].y))
            }
        }
    }
    let bb = path.boundingBoxOfPath
    var t = CGAffineTransform(translationX: (S - bb.width) / 2 - bb.minX, y: bottom - bb.minY)
    return path.copy(using: &t)!
}

// silver letters: a shadow, a dark edge, brushed silver, and a warm rim from the planet below
func silver(_ glyphs: CGPath, edge: CGFloat, shadow: CGFloat) {
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -shadow), blur: shadow * 1.8, color: color(0, 0, 0, 0.8))
    ctx.addPath(glyphs)
    ctx.setFillColor(color(0.1, 0.1, 0.12))
    ctx.fillPath()
    ctx.restoreGState()
    ctx.addPath(glyphs)
    ctx.setStrokeColor(color(0.05, 0.05, 0.07))
    ctx.setLineWidth(edge)
    ctx.strokePath()
    ctx.saveGState()
    ctx.addPath(glyphs)
    ctx.clip()
    let gb = glyphs.boundingBoxOfPath
    let metal = CGGradient(colorsSpace: cs, colors: [color(0.98, 0.98, 1), color(0.62, 0.64, 0.70), color(0.92, 0.93, 0.96), color(0.45, 0.47, 0.52)] as CFArray,
                           locations: [0, 0.45, 0.6, 1])!
    ctx.drawLinearGradient(metal, start: CGPoint(x: 0, y: gb.maxY), end: CGPoint(x: 0, y: gb.minY), options: [])
    let rim = CGGradient(colorsSpace: cs, colors: [color(1, 0.55, 0.2, 0), color(1, 0.55, 0.2, 0.45)] as CFArray, locations: [0, 1])!
    ctx.drawLinearGradient(rim, start: CGPoint(x: 0, y: gb.minY + gb.height * 0.35), end: CGPoint(x: 0, y: gb.minY), options: [])
    ctx.restoreGState()
}

let bold = { (size: CGFloat) in NSFont(name: "Futura-Bold", size: size) ?? NSFont.boldSystemFont(ofSize: size) }
silver(textPath("EV", bold(330), kern: -10, bottom: 515), edge: 12, shadow: 9)
silver(textPath("NOVA", bold(138), kern: 34, bottom: 368), edge: 7, shadow: 6)

// "NATIVE", small, lit on the planet's face
let medium = NSFont(name: "Futura-Medium", size: 66) ?? NSFont.systemFont(ofSize: 66, weight: .medium)
let native = textPath("NATIVE", medium, kern: 30, bottom: 178)
ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -3), blur: 8, color: color(0.25, 0.03, 0, 0.9))
ctx.addPath(native)
ctx.setFillColor(color(1, 0.95, 0.84))
ctx.fillPath()
ctx.restoreGState()

// a thin metal bezel
ctx.restoreGState()
ctx.addPath(tilePath)
ctx.setStrokeColor(color(0.55, 0.57, 0.62, 0.9))
ctx.setLineWidth(6)
ctx.strokePath()

let img = ctx.makeImage()!
let rep = NSBitmapImageRep(cgImage: img)
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))
print("wrote \(out)")
