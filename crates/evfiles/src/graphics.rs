//! Nova's graphics as pictures: its sprites (`rlëD`, `rlë8`) and QuickDraw pictures (`PICT`)
//! decoded to RGBA, made smaller, and written as PNG. This is how a plug-in's own graphics become
//! its picture in the library (docs/plugin-format.md section 6).
//!
//! The sprite format and the PICT opcodes follow the site's extractor (site/design/extract_art.py),
//! which reads the game's own 16-bit sprites and pictures. Plug-ins also bring 8-bit sprites and
//! more kinds of picture, read here too, version 1 pictures (EV's sprite masks) among them, and
//! QuickTime-compressed ones (JPEG and the like, src/quicktime.rs).

use crate::bytes::{be16, be32, slice, u8_at};
use crate::{Result, bad};
use std::collections::HashMap;
use std::io::Write;

/// Pictures bigger than this on a side aren't read.
const MAX_DECODE: usize = 4096;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Image {
    pub width: usize,
    pub height: usize,
    /// Four bytes a pixel (red, green, blue, alpha), rows top to bottom.
    pub rgba: Vec<u8>,
}

impl Image {
    /// All transparent.
    pub fn new(width: usize, height: usize) -> Image {
        Image {
            width,
            height,
            rgba: vec![0; width * height * 4],
        }
    }

    fn put(&mut self, x: i64, y: i64, c: [u8; 4]) {
        if x >= 0 && y >= 0 && (x as usize) < self.width && (y as usize) < self.height {
            let o = (y as usize * self.width + x as usize) * 4;
            self.rgba[o..o + 4].copy_from_slice(&c);
        }
    }

    fn at(&self, x: usize, y: usize) -> [u8; 4] {
        let o = (y * self.width + x) * 4;
        self.rgba[o..o + 4].try_into().unwrap()
    }

    /// A rectangle of it, clipped to it.
    pub fn crop(&self, x: usize, y: usize, width: usize, height: usize) -> Image {
        let x = x.min(self.width);
        let y = y.min(self.height);
        let (w, h) = (width.min(self.width - x), height.min(self.height - y));
        let mut out = Image::new(w, h);
        for row in 0..h {
            let src = ((y + row) * self.width + x) * 4;
            out.rgba[row * w * 4..(row + 1) * w * 4].copy_from_slice(&self.rgba[src..src + w * 4]);
        }
        out
    }

    /// Without its fully transparent edges. Nothing left if it's all transparent.
    pub fn trim(&self) -> Image {
        let seen = |x: usize, y: usize| self.rgba[(y * self.width + x) * 4 + 3] != 0;
        let rows: Vec<usize> = (0..self.height)
            .filter(|&y| (0..self.width).any(|x| seen(x, y)))
            .collect();
        let cols: Vec<usize> = (0..self.width)
            .filter(|&x| (0..self.height).any(|y| seen(x, y)))
            .collect();
        match (rows.first(), rows.last(), cols.first(), cols.last()) {
            (Some(&t), Some(&b), Some(&l), Some(&r)) => self.crop(l, t, r - l + 1, b - t + 1),
            _ => Image::new(0, 0),
        }
    }

    /// This image, see-through wherever `other` (the same size or larger) is.
    pub fn alpha_from(&self, other: &Image) -> Image {
        let mut out = self.clone();
        for y in 0..self.height {
            for x in 0..self.width {
                let shown = x < other.width && y < other.height && other.at(x, y)[3] != 0;
                if !shown {
                    out.rgba[(y * self.width + x) * 4 + 3] = 0;
                }
            }
        }
        out
    }

    /// Made see-through where a mask picture is light (QuickDraw masks are black where the sprite
    /// shows) or where the mask doesn't reach.
    pub fn masked(&self, mask: &Image) -> Image {
        let mut out = self.clone();
        for y in 0..self.height {
            for x in 0..self.width {
                let show = x < mask.width && y < mask.height && {
                    let [r, g, b, a] = mask.at(x, y);
                    a != 0 && (r as u32 * 299 + g as u32 * 587 + b as u32 * 114) < 128_000
                };
                if !show {
                    out.rgba[(y * self.width + x) * 4 + 3] = 0;
                }
            }
        }
        out
    }

    /// How many different colours its visible pixels have, counting up to `max`.
    pub fn colours(&self, max: usize) -> usize {
        let mut seen: Vec<[u8; 3]> = Vec::new();
        for p in self.rgba.chunks_exact(4) {
            if p[3] != 0 && !seen.contains(&[p[0], p[1], p[2]]) {
                seen.push([p[0], p[1], p[2]]);
                if seen.len() >= max {
                    break;
                }
            }
        }
        seen.len()
    }

    /// Made to fit within `max` × `max`, keeping its shape: each new pixel is the average of the
    /// old ones under it (weighted by how much of each it covers, and by their opacity). Never
    /// made bigger.
    pub fn fit(&self, max: usize) -> Image {
        if self.width <= max && self.height <= max {
            return self.clone();
        }
        let scale = max as f64 / self.width.max(self.height) as f64;
        let nw = ((self.width as f64 * scale).round() as usize).clamp(1, max);
        let nh = ((self.height as f64 * scale).round() as usize).clamp(1, max);
        let xs = weights(self.width, nw);
        let ys = weights(self.height, nh);
        let mut out = Image::new(nw, nh);
        for (oy, wy) in ys.iter().enumerate() {
            for (ox, wx) in xs.iter().enumerate() {
                let (mut r, mut g, mut b, mut a, mut total) = (0f64, 0f64, 0f64, 0f64, 0f64);
                for &(sy, fy) in wy {
                    for &(sx, fx) in wx {
                        let w = fx * fy;
                        let [pr, pg, pb, pa] = self.at(sx, sy);
                        let wa = w * pa as f64;
                        r += pr as f64 * wa;
                        g += pg as f64 * wa;
                        b += pb as f64 * wa;
                        a += wa;
                        total += w;
                    }
                }
                let c = if a > 0.0 {
                    [
                        (r / a).round() as u8,
                        (g / a).round() as u8,
                        (b / a).round() as u8,
                        (a / total).round() as u8,
                    ]
                } else {
                    [0; 4]
                };
                out.put(ox as i64, oy as i64, c);
            }
        }
        out
    }

    /// As a PNG: with a palette when it has 256 colours or fewer, otherwise RGB (RGBA if any pixel
    /// isn't opaque), compressed as tightly as zlib goes. The same image always gives the same
    /// bytes.
    pub fn png(&self) -> Vec<u8> {
        let opaque = self.rgba.chunks_exact(4).all(|p| p[3] == 255);
        let mut palette: Vec<[u8; 4]> = Vec::new();
        let mut index: HashMap<[u8; 4], u8> = HashMap::new();
        for p in self.rgba.chunks_exact(4) {
            let c: [u8; 4] = p.try_into().unwrap();
            if let std::collections::hash_map::Entry::Vacant(e) = index.entry(c) {
                if palette.len() == 256 {
                    palette.clear();
                    break;
                }
                e.insert(palette.len() as u8);
                palette.push(c);
            }
        }
        let (colour_type, raw) = if !palette.is_empty() {
            let mut raw = Vec::with_capacity((self.width + 1) * self.height);
            for row in self.rgba.chunks_exact(self.width.max(1) * 4) {
                raw.push(0);
                raw.extend(
                    row.chunks_exact(4)
                        .map(|p| index[&<[u8; 4]>::try_from(p).unwrap()]),
                );
            }
            (3u8, raw)
        } else {
            let bpp = if opaque { 3 } else { 4 };
            let rows: Vec<Vec<u8>> = self
                .rgba
                .chunks_exact(self.width.max(1) * 4)
                .map(|row| {
                    row.chunks_exact(4)
                        .flat_map(|p| p[..bpp].to_vec())
                        .collect()
                })
                .collect();
            (if opaque { 2 } else { 6 }, filter_rows(&rows, bpp))
        };
        let mut out = b"\x89PNG\r\n\x1a\n".to_vec();
        let mut ihdr = Vec::new();
        ihdr.extend((self.width as u32).to_be_bytes());
        ihdr.extend((self.height as u32).to_be_bytes());
        ihdr.extend([8, colour_type, 0, 0, 0]);
        chunk(&mut out, b"IHDR", &ihdr);
        if colour_type == 3 {
            let plte: Vec<u8> = palette.iter().flat_map(|c| [c[0], c[1], c[2]]).collect();
            chunk(&mut out, b"PLTE", &plte);
            if let Some(last) = palette.iter().rposition(|c| c[3] != 255) {
                let trns: Vec<u8> = palette[..=last].iter().map(|c| c[3]).collect();
                chunk(&mut out, b"tRNS", &trns);
            }
        }
        let mut z = flate2::write::ZlibEncoder::new(Vec::new(), flate2::Compression::best());
        z.write_all(&raw).expect("writing to memory");
        chunk(&mut out, b"IDAT", &z.finish().expect("writing to memory"));
        chunk(&mut out, b"IEND", &[]);
        out
    }
}

/// For each of `to` new pixels along a side of `from` old ones: the old pixels it covers, and how
/// much of each.
fn weights(from: usize, to: usize) -> Vec<Vec<(usize, f64)>> {
    let step = from as f64 / to as f64;
    (0..to)
        .map(|i| {
            let (a, b) = (i as f64 * step, (i + 1) as f64 * step);
            let mut v = Vec::new();
            let mut s = a.floor() as usize;
            while (s as f64) < b && s < from {
                let cover = (b.min(s as f64 + 1.0) - a.max(s as f64)).max(0.0);
                if cover > 0.0 {
                    v.push((s, cover));
                }
                s += 1;
            }
            v
        })
        .collect()
}

/// Each row with the PNG filter that leaves the smallest sum of bytes (as signed), the usual
/// heuristic: none, sub, up, average or Paeth.
fn filter_rows(rows: &[Vec<u8>], bpp: usize) -> Vec<u8> {
    let mut out = Vec::new();
    let empty = vec![0u8; rows.first().map_or(0, Vec::len)];
    for (y, row) in rows.iter().enumerate() {
        let up = if y == 0 { &empty } else { &rows[y - 1] };
        let mut best: Option<(u64, u8, Vec<u8>)> = None;
        for f in 0..5u8 {
            let line: Vec<u8> = (0..row.len())
                .map(|i| {
                    let a = if i >= bpp { row[i - bpp] } else { 0 };
                    let b = up[i];
                    let c = if i >= bpp { up[i - bpp] } else { 0 };
                    row[i].wrapping_sub(match f {
                        0 => 0,
                        1 => a,
                        2 => b,
                        3 => ((a as u16 + b as u16) / 2) as u8,
                        _ => paeth(a, b, c),
                    })
                })
                .collect();
            let cost: u64 = line.iter().map(|&v| (v as i8).unsigned_abs() as u64).sum();
            if best.as_ref().is_none_or(|(c, _, _)| cost < *c) {
                best = Some((cost, f, line));
            }
        }
        let (_, f, line) = best.unwrap();
        out.push(f);
        out.extend(line);
    }
    out
}

fn paeth(a: u8, b: u8, c: u8) -> u8 {
    let p = a as i16 + b as i16 - c as i16;
    let (pa, pb, pc) = (
        (p - a as i16).abs(),
        (p - b as i16).abs(),
        (p - c as i16).abs(),
    );
    if pa <= pb && pa <= pc {
        a
    } else if pb <= pc {
        b
    } else {
        c
    }
}

fn chunk(out: &mut Vec<u8>, kind: &[u8; 4], data: &[u8]) {
    out.extend((data.len() as u32).to_be_bytes());
    out.extend(kind);
    out.extend(data);
    let mut crc = flate2::Crc::new();
    crc.update(kind);
    crc.update(data);
    out.extend(crc.sum().to_be_bytes());
}

/// A 16-bit colour, five bits each of red, green and blue.
pub(crate) fn rgb555(v: u16) -> [u8; 4] {
    let c = |n: u16| ((n << 3) | (n >> 2)) as u8;
    [c((v >> 10) & 31), c((v >> 5) & 31), c(v & 31), 255]
}

/// The Mac's standard 256 colours (the system's 8-bit `clut`), which `rlë8` sprites use: a 6×6×6
/// cube from white down (black left to the end), then ten shades each of red, green, blue and grey,
/// then black.
pub fn mac_colour(i: u8) -> [u8; 4] {
    const LEVELS: [u8; 6] = [0xFF, 0xCC, 0x99, 0x66, 0x33, 0x00];
    const RAMP: [u8; 10] = [0xEE, 0xDD, 0xBB, 0xAA, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11];
    let i = i as usize;
    match i {
        0..=214 => [LEVELS[i / 36], LEVELS[i / 6 % 6], LEVELS[i % 6], 255],
        215..=224 => [RAMP[i - 215], 0, 0, 255],
        225..=234 => [0, RAMP[i - 225], 0, 255],
        235..=244 => [0, 0, RAMP[i - 235], 255],
        245..=254 => [RAMP[i - 245], RAMP[i - 245], RAMP[i - 245], 255],
        _ => [0, 0, 0, 255],
    }
}

/// The first frame of a sprite: `rlëD` (16-bit colour) or `rlë8` (8-bit, in [`mac_colour`]). A
/// 16-byte header (width, height, depth, palette, frames), then for each frame a stream of 4-byte
/// tokens, an opcode in the top byte and a byte count in the low 24 bits: 0 ends the frame, 1
/// starts the next line, 2 gives pixels (padded to 4 bytes), 3 skips transparent ones, and 4
/// repeats the colour in the 4 bytes that follow.
pub fn sprite_frame(data: &[u8]) -> Result<Image> {
    Ok(sprite_frames_upto(data, 1)?.remove(0))
}

/// Every frame of a sprite, as [`sprite_frame`] reads the first.
pub fn sprite_frames(data: &[u8]) -> Result<Vec<Image>> {
    let count = be16(data, 8)? as i16;
    sprite_frames_upto(data, count.max(1) as usize)
}

fn sprite_frames_upto(data: &[u8], count: usize) -> Result<Vec<Image>> {
    let (w, h, depth) = (
        be16(data, 0)? as i16,
        be16(data, 2)? as i16,
        be16(data, 4)? as i16,
    );
    if w <= 0 || h <= 0 || w as usize > MAX_DECODE || h as usize > MAX_DECODE {
        return bad(format!("sprite of {w}×{h}"));
    }
    let bpp = match depth {
        16 => 2,
        8 => 1,
        _ => return bad(format!("{depth}-bit sprite")),
    };
    let colour = |px: &[u8], i: usize| {
        if bpp == 2 {
            rgb555(u16::from_be_bytes([px[2 * i], px[2 * i + 1]]))
        } else {
            mac_colour(px[i])
        }
    };
    let mut frames = Vec::new();
    let mut p = 16usize;
    while frames.len() < count {
        let mut img = Image::new(w as usize, h as usize);
        let (mut x, mut y) = (0i64, -1i64);
        loop {
            let tok = be32(data, p)?;
            p += 4;
            let (op, n) = (tok >> 24, (tok & 0xff_ffff) as usize);
            match op {
                0 => break,
                1 => (x, y) = (0, y + 1),
                2 => {
                    let px = slice(data, p, n)?;
                    for i in 0..n / bpp {
                        img.put(x, y, colour(px, i));
                        x += 1;
                    }
                    p += n + (n.wrapping_neg() & 3);
                }
                3 => x += (n / bpp) as i64,
                4 => {
                    let c = slice(data, p, 4)?;
                    p += 4;
                    for i in 0..n / bpp {
                        img.put(x, y, colour(c, if bpp == 2 { 0 } else { i % 4 }));
                        x += 1;
                    }
                }
                _ => return bad(format!("sprite opcode {op}")),
            }
        }
        frames.push(img);
    }
    Ok(frames)
}

/// Frames written as an `rlëD` sprite, the format [`sprite_frame`] reads: 16-bit colour, each line
/// a line-start token (its count the bytes of the line's tokens that follow), then runs of
/// transparent pixels (skipped, none at a line's end) and of pixels, the frame ended by a 0 token.
/// A pixel shows where its alpha is at least half. All frames take the first one's size.
pub fn encode_rled(frames: &[Image]) -> Vec<u8> {
    let (w, h) = frames
        .first()
        .map(|f| (f.width, f.height))
        .unwrap_or((0, 0));
    let mut out = Vec::new();
    for v in [w as u16, h as u16, 16, 0, frames.len() as u16, 0, 0, 0] {
        out.extend_from_slice(&v.to_be_bytes());
    }
    let token = |out: &mut Vec<u8>, op: u32, n: usize| {
        out.extend_from_slice(&((op << 24) | (n as u32 & 0xff_ffff)).to_be_bytes())
    };
    for f in frames {
        let shows = |x: usize, y: usize| x < f.width && y < f.height && f.at(x, y)[3] >= 128;
        for y in 0..h {
            let line = out.len();
            token(&mut out, 1, 0);
            let mut x = 0;
            while x < w {
                let start = x;
                if !shows(x, y) {
                    while x < w && !shows(x, y) {
                        x += 1;
                    }
                    if x < w {
                        token(&mut out, 3, (x - start) * 2);
                    }
                } else {
                    while x < w && shows(x, y) {
                        x += 1;
                    }
                    token(&mut out, 2, (x - start) * 2);
                    for px in start..x {
                        let [r, g, b, _] = f.at(px, y);
                        let v = ((r as u16 >> 3) << 10) | ((g as u16 >> 3) << 5) | (b as u16 >> 3);
                        out.extend_from_slice(&v.to_be_bytes());
                    }
                    if (x - start) % 2 == 1 {
                        out.extend_from_slice(&[0, 0]);
                    }
                }
            }
            let n = (out.len() - line - 4) as u32;
            out[line..line + 4].copy_from_slice(&((1 << 24) | n).to_be_bytes());
        }
        token(&mut out, 0, 0);
    }
    out
}

#[derive(Clone, Copy, Debug)]
struct Rect {
    top: i64,
    left: i64,
    bottom: i64,
    right: i64,
}

impl Rect {
    fn read(d: &[u8], p: usize) -> Result<Rect> {
        let v = |o| -> Result<i64> { Ok(be16(d, p + o)? as i16 as i64) };
        Ok(Rect {
            top: v(0)?,
            left: v(2)?,
            bottom: v(4)?,
            right: v(6)?,
        })
    }
    fn width(&self) -> i64 {
        self.right - self.left
    }
    fn height(&self) -> i64 {
        self.bottom - self.top
    }
}

/// PackBits: runs of literal bytes and repeated ones, in units of `unit` bytes.
pub(crate) fn unpack_bits(src: &[u8], want: usize, unit: usize) -> Vec<u8> {
    let mut out = Vec::with_capacity(want * unit);
    let mut i = 0;
    while out.len() < want * unit && i < src.len() {
        let c = src[i] as usize;
        i += 1;
        if c < 128 {
            let n = (c + 1) * unit;
            out.extend_from_slice(&src[i..(i + n).min(src.len())]);
            i += n;
        } else if c > 128 {
            let run = &src[i..(i + unit).min(src.len())];
            for _ in 0..257 - c {
                out.extend_from_slice(run);
            }
            i += unit;
        }
    }
    out.resize(want * unit, 0);
    out
}

/// How many bytes of data follow a version 2 picture's opcode (Inside Macintosh: Imaging With
/// QuickDraw, appendix A), for the opcodes that only draw lines, shapes and text, or set the pen.
fn data_len(op: u16, d: &[u8], p: usize) -> Result<usize> {
    let word = || -> Result<usize> { Ok(be16(d, p)? as usize) };
    Ok(match op {
        0x0000 | 0x0017..=0x0019 | 0x001C | 0x001E => 0,
        0x0038..=0x003F | 0x0048..=0x004F | 0x0058..=0x005F | 0x0078..=0x007F => 0,
        0x0088..=0x008F | 0x00B0..=0x00CF | 0x8000..=0x80FF => 0,
        0x0004 => 1,
        0x0003 | 0x0005 | 0x0008 | 0x000D | 0x0011 | 0x0015 | 0x0016 | 0x0023 | 0x00A0 => 2,
        0x0006 | 0x0007 | 0x000B | 0x000C | 0x000E | 0x000F | 0x0021 | 0x0068..=0x006F => 4,
        0x001A | 0x001B | 0x001D | 0x001F | 0x0022 => 6,
        0x0002 | 0x0009 | 0x000A | 0x0010 | 0x0020 => 8,
        0x0030..=0x0037 | 0x0040..=0x0047 | 0x0050..=0x0057 => 8,
        0x0060..=0x0067 => 12,
        // A region or polygon: its first word is its size, itself included.
        0x0001 | 0x0070..=0x0077 | 0x0080..=0x0087 => word()?,
        0x0024..=0x0027 | 0x002C..=0x002F | 0x0092..=0x0097 | 0x009C..=0x009F => 2 + word()?,
        0x00A2..=0x00AF => 2 + word()?,
        0x00A1 => 4 + be16(d, p + 2)? as usize,
        0x0028 => 5 + u8_at(d, p + 4)? as usize,
        0x0029 | 0x002A => 2 + u8_at(d, p + 1)? as usize,
        0x002B => 3 + u8_at(d, p + 2)? as usize,
        0x00D0..=0x00FE | 0x8100..=0xFFFF => 4 + be32(d, p)? as usize,
        0x0100..=0x7FFF => (op >> 8) as usize * 2,
        _ => return bad(format!("PICT opcode {op:04x}")),
    })
}

/// A QuickDraw picture, version 1 or 2, drawn into its frame: its bitmaps and pixel maps (`BitsRect`,
/// `PackBitsRect`, `DirectBitsRect` and their region forms), 1 to 8 bits with a colour table or 16
/// or 32 bits direct; and QuickTime-compressed images (src/quicktime.rs), after which pixel maps
/// are QuickTime's message to readers without it ("QuickTime and a … decompressor are needed to
/// see this picture") and are passed over. A picture with none of
/// those is drawn from its rectangles and ovals, in the pen's and the fill's patterns, as some
/// sprite masks are; elsewhere shapes are only backgrounds and borders, and are passed over, as are
/// lines, other shapes and text. Whatever nothing covers stays transparent. A picture that stops
/// where an opcode would start has lost only its end marker, and ends there.
pub fn pict(d: &[u8]) -> Result<Image> {
    pict_layout(d).map(|(img, _)| img)
}

/// Things in a picture the game may not draw as they are (crates/evfiles/src/port.rs,
/// `redraw_pictures`).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct PictLayout {
    /// QuickTime images (opcode 0x8200, or Photoshop's uncompressed 0x8201), which the game draws
    /// only through QuickTime.
    pub quicktime: bool,
    /// Each rectangular clip region, by where its rectangle is (top, left, bottom and right, after
    /// the region's size), as long as no `Origin` opcode has moved the picture's coordinates
    /// before it: so it's in the frame's coordinates.
    pub clips: Vec<usize>,
    /// A pixel map drawn into a band 8 or more rows shorter than the clip region (as large
    /// pictures cut into bands are): the game's picture code crashes on most of them.
    /// (The clip region as cut to the frame, as `redraw_pictures` cuts it.)
    pub short_bands: bool,
}

/// A picture as `pict` reads it, and its [`PictLayout`].
pub fn pict_layout(d: &[u8]) -> Result<(Image, PictLayout)> {
    let frame = Rect::read(d, 2)?;
    let (fw, fh) = (frame.width(), frame.height());
    if fw <= 0 || fh <= 0 || fw as usize > MAX_DECODE || fh as usize > MAX_DECODE {
        return bad(format!("picture of {fw}×{fh}"));
    }
    // Version 1: one-byte opcodes, unaligned, after the two-byte version opcode 0x11 0x01.
    let v1 = be16(d, 10)? == 0x1101;
    if !v1 && (be16(d, 10)? != 0x0011 || be16(d, 12)? != 0x02FF) {
        return bad("neither a version 1 nor a version 2 picture");
    }
    let mut img = Image::new(fw as usize, fh as usize);
    let (mut pen, mut shapes, mut drew_shapes) = (Pen::new(), img.clone(), false);
    let (mut p, mut drew, mut quicktime) = (if v1 { 12usize } else { 14 }, false, false);
    let mut layout = PictLayout::default();
    let (mut moved, mut clip_height) = (false, None);
    loop {
        if !v1 {
            p += p & 1;
        }
        if p + if v1 { 1 } else { 2 } > d.len() {
            break;
        }
        let op = if v1 {
            p += 1;
            u8_at(d, p - 1)? as u16
        } else {
            p += 2;
            be16(d, p - 2)?
        };
        match op {
            0x0011 if v1 => p += 1,
            0x009A | 0x009B if v1 => {
                return bad(format!("PICT opcode {op:02x} in a version 1 picture"));
            }
            0x00FF => break,
            0x0090 | 0x0091 | 0x0098 | 0x0099 | 0x009A | 0x009B if quicktime => {
                p = pixmap(d, p, op, &mut Image::new(0, 0), frame)?.0;
            }
            0x0090 | 0x0091 | 0x0098 | 0x0099 | 0x009A | 0x009B => {
                let dst;
                (p, dst) = pixmap(d, p, op, &mut img, pen.moved(frame))?;
                drew = true;
                layout.short_bands |= clip_height.is_some_and(|h| h - dst.height() >= 8);
            }
            0x8200 => {
                let len = (be32(d, p)? as usize).min(d.len() - p - 4);
                compressed(d, p + 4, len, &mut img, pen.moved(frame))?;
                p += 4 + len;
                (drew, quicktime, layout.quicktime) = (true, true, true);
            }
            0x0012..=0x0014 => return bad("a pixel pattern"),
            // Everything else, 0x8201 among them: an uncompressed QuickTime image's matte (its
            // see-through parts), before the pixel map that has its pixels.
            _ => {
                let len = data_len(op, d, p)?;
                drew_shapes |= pen.take(op, d, p, &mut shapes, frame)?;
                layout.quicktime |= op == 0x8201;
                moved |= op == 0x000C;
                if op == 0x0001 && be16(d, p)? == 10 {
                    // As redraw_pictures leaves it: cut to the frame.
                    let c = Rect::read(d, p + 2)?;
                    clip_height = Some(if moved {
                        c.height()
                    } else {
                        c.bottom.min(frame.bottom) - c.top.max(frame.top)
                    });
                    if !moved {
                        layout.clips.push(p + 2);
                    }
                }
                p += len;
            }
        }
    }
    match (drew, drew_shapes) {
        (true, _) => Ok((img, layout)),
        (false, true) => Ok((shapes, layout)),
        (false, false) => bad("no pixels in the picture"),
    }
}

/// A picture of `img` as Nova's own are written: version 2, framed at 0,0, with one 32-bit
/// `DirectBitsRect` packed a component at a time (packType 4, red, green and blue). What's
/// transparent is drawn black. None for a picture wider than a pixel map's row can be (4,095).
pub fn encode_pict(img: &Image) -> Option<Vec<u8>> {
    let (w, h) = (img.width, img.height);
    let rb = w * 4;
    if w == 0 || h == 0 || rb > 0x3FFF || h > i16::MAX as usize {
        return None;
    }
    let rect = |d: &mut Vec<u8>| {
        for v in [0u16, 0, h as u16, w as u16] {
            d.extend(v.to_be_bytes());
        }
    };
    let mut d = vec![0, 0];
    rect(&mut d);
    d.extend([0x00, 0x11, 0x02, 0xFF]);
    // The extended version 2 header: 72 dpi, and the frame again.
    d.extend([0x0C, 0x00, 0xFF, 0xFE, 0, 0, 0, 0x48, 0, 0, 0, 0x48, 0, 0]);
    rect(&mut d);
    d.extend([0; 4]);
    d.extend([0x00, 0x01, 0x00, 0x0A]); // the clip region: the frame
    rect(&mut d);
    d.extend([0x00, 0x9A, 0, 0, 0, 0xFF]); // DirectBitsRect, and a base address
    d.extend((0x8000 | rb as u16).to_be_bytes());
    rect(&mut d);
    // Version 0, packType 4, packSize 0, 72 dpi, RGBDirect, 32 bits in 3 components of 8, and
    // no planes, colour table or reserved.
    d.extend([
        0, 0, 0, 4, 0, 0, 0, 0, 0, 0x48, 0, 0, 0, 0x48, 0, 0, 0, 0x10, 0, 0x20, 0, 3, 0, 8,
    ]);
    d.extend([0; 12]);
    rect(&mut d); // from all of it
    rect(&mut d); // to all of the frame
    d.extend([0, 0]); // srcCopy
    for y in 0..h {
        let row = &img.rgba[y * w * 4..(y + 1) * w * 4];
        if rb < 8 {
            // Rows this short aren't packed: each pixel as it is (an unused byte, then RGB).
            for px in row.chunks(4) {
                d.extend([0, px[0], px[1], px[2]]);
            }
            continue;
        }
        let planes: Vec<u8> = (0..3)
            .flat_map(|c| row.chunks(4).map(move |px| px[c]))
            .collect();
        let packed = pack_bits(&planes);
        if rb > 250 {
            d.extend((packed.len() as u16).to_be_bytes());
        } else {
            d.push(packed.len() as u8);
        }
        d.extend(packed);
    }
    if d.len() % 2 == 1 {
        d.push(0);
    }
    d.extend([0x00, 0xFF]);
    let size = (d.len() as u16).to_be_bytes(); // the low 16 bits, as QuickDraw keeps them
    d[..2].copy_from_slice(&size);
    Some(d)
}

/// PackBits, a byte at a time: runs of three or more of the same byte, and literals between.
fn pack_bits(src: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(src.len() + src.len() / 128 + 1);
    let mut i = 0;
    while i < src.len() {
        let mut run = 1;
        while i + run < src.len() && run < 128 && src[i + run] == src[i] {
            run += 1;
        }
        if run >= 3 {
            out.extend([(257 - run) as u8, src[i]]);
            i += run;
            continue;
        }
        let start = i;
        while i < src.len() && i - start < 128 {
            if i + 2 < src.len() && src[i] == src[i + 1] && src[i] == src[i + 2] {
                break;
            }
            i += 1;
        }
        out.push((i - start - 1) as u8);
        out.extend_from_slice(&src[start..i]);
    }
    out
}

/// What a picture draws its shapes with, as its opcodes set it.
struct Pen {
    fg: [u8; 4],
    bk: [u8; 4],
    pen: [u8; 8],
    fill: [u8; 8],
    /// The pen's width and height, for frames.
    size: (i64, i64),
    /// Where the picture's coordinates have been moved to (`Origin`'s offsets, added up): a point
    /// at (h, v) is drawn at (h, v) less this.
    origin: (i64, i64),
    /// The clip rectangle, where it's drawn.
    clip: Option<Rect>,
    /// The last shape's rectangle, which the "same" opcodes draw again.
    last: Rect,
}

impl Pen {
    fn new() -> Pen {
        Pen {
            fg: [0, 0, 0, 255],
            bk: [255, 255, 255, 255],
            pen: [0xFF; 8],
            fill: [0xFF; 8],
            size: (1, 1),
            origin: (0, 0),
            clip: None,
            last: Rect {
                top: 0,
                left: 0,
                bottom: 0,
                right: 0,
            },
        }
    }

    /// A rectangle in the picture's coordinates as they now are, where it's drawn.
    fn place(&self, r: Rect) -> Rect {
        Rect {
            top: r.top - self.origin.1,
            left: r.left - self.origin.0,
            bottom: r.bottom - self.origin.1,
            right: r.right - self.origin.0,
        }
    }

    /// The picture's frame in its coordinates as they now are.
    fn moved(&self, frame: Rect) -> Rect {
        Rect {
            top: frame.top + self.origin.1,
            left: frame.left + self.origin.0,
            bottom: frame.bottom + self.origin.1,
            right: frame.right + self.origin.0,
        }
    }

    /// Takes one opcode's data at `p`: a change of pen, colour, origin or clip, or a rectangle or
    /// oval drawn into `img`. Returns whether anything was drawn.
    fn take(&mut self, op: u16, d: &[u8], p: usize, img: &mut Image, frame: Rect) -> Result<bool> {
        let word = |o: usize| -> Result<i64> { Ok(be16(d, p + o)? as i16 as i64) };
        let rgb =
            || -> Result<[u8; 4]> { Ok([u8_at(d, p)?, u8_at(d, p + 2)?, u8_at(d, p + 4)?, 255]) };
        match op {
            0x0001 if be16(d, p)? >= 10 => self.clip = Some(self.place(Rect::read(d, p + 2)?)),
            0x0007 => self.size = (word(2)?, word(0)?),
            0x0009 => self.pen = slice(d, p, 8)?.try_into().unwrap(),
            0x000A => self.fill = slice(d, p, 8)?.try_into().unwrap(),
            0x000C => self.origin = (self.origin.0 + word(0)?, self.origin.1 + word(2)?),
            0x000E => self.fg = classic(be32(d, p)?).unwrap_or([0, 0, 0, 255]),
            0x000F => self.bk = classic(be32(d, p)?).unwrap_or([255, 255, 255, 255]),
            0x001A => self.fg = rgb()?,
            0x001B => self.bk = rgb()?,
            0x0030..=0x0034 | 0x0050..=0x0054 => {
                self.last = Rect::read(d, p)?;
                return Ok(self.shape(img, frame, op >= 0x0050, op & 7));
            }
            0x0038..=0x003C | 0x0058..=0x005C => {
                return Ok(self.shape(img, frame, op >= 0x0058, op & 7));
            }
            // Rounded rectangles and arcs aren't drawn, but their rectangle is the last.
            0x0040..=0x0044 | 0x0060..=0x0064 => self.last = Rect::read(d, p)?,
            _ => {}
        }
        Ok(false)
    }

    /// The last rectangle or the oval in it: framed (`verb` 0, with the pen), painted (1, in the
    /// pen's pattern), erased (2, to the background colour), inverted (3) or filled (4, in the
    /// fill's pattern).
    fn shape(&self, img: &mut Image, frame: Rect, oval: bool, verb: u16) -> bool {
        let r = self.place(self.last);
        let (pw, ph) = self.size;
        if r.width() <= 0 || r.height() <= 0 || (verb == 0 && (pw <= 0 || ph <= 0)) {
            return false;
        }
        let inner = Rect {
            top: r.top + ph,
            left: r.left + pw,
            bottom: r.bottom - ph,
            right: r.right - pw,
        };
        let inside = |x: i64, y: i64, r: &Rect| {
            if !oval {
                return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
            }
            let (w, h) = (r.width() as f64, r.height() as f64);
            let dx = (x - r.left) as f64 * 2.0 / w + 1.0 / w - 1.0;
            let dy = (y - r.top) as f64 * 2.0 / h + 1.0 / h - 1.0;
            w > 0.0 && h > 0.0 && dx * dx + dy * dy <= 1.0
        };
        let clip = self.clip.unwrap_or(frame);
        let mut drew = false;
        for y in r.top.max(frame.top).max(clip.top)..r.bottom.min(frame.bottom).min(clip.bottom) {
            for x in r.left.max(frame.left).max(clip.left)..r.right.min(frame.right).min(clip.right)
            {
                if !inside(x, y, &r) || (verb == 0 && inside(x, y, &inner)) {
                    continue;
                }
                let (ix, iy) = ((x - frame.left) as usize, (y - frame.top) as usize);
                let c = match verb {
                    0 | 1 => self.pattern(&self.pen, x, y),
                    2 => self.bk,
                    3 => {
                        let [r, g, b, a] = img.at(ix, iy);
                        match a {
                            0 => [0, 0, 0, 255],
                            _ => [255 - r, 255 - g, 255 - b, 255],
                        }
                    }
                    _ => self.pattern(&self.fill, x, y),
                };
                img.put(ix as i64, iy as i64, c);
                drew = true;
            }
        }
        drew
    }

    /// A pattern's colour at a point: the foreground where its bit is set, else the background.
    fn pattern(&self, pat: &[u8; 8], x: i64, y: i64) -> [u8; 4] {
        if pat[y.rem_euclid(8) as usize] >> (7 - x.rem_euclid(8)) & 1 == 1 {
            self.fg
        } else {
            self.bk
        }
    }
}

/// QuickDraw's eight colours of old (`ForeColor` and `BackColor`).
fn classic(c: u32) -> Option<[u8; 4]> {
    Some(match c {
        30 => [255, 255, 255, 255],
        33 => [0, 0, 0, 255],
        69 => [255, 255, 0, 255],
        137 => [255, 0, 255, 255],
        205 => [255, 0, 0, 255],
        273 => [0, 255, 255, 255],
        341 => [0, 255, 0, 255],
        409 => [0, 0, 255, 255],
        _ => return None,
    })
}

/// A QuickTime-compressed image (opcode 0x8200; its data from `p`, `len` bytes), decoded and drawn
/// where its matrix puts it, moved and scaled.
fn compressed(d: &[u8], p: usize, len: usize, img: &mut Image, frame: Rect) -> Result<()> {
    let data = slice(d, p, len)?;
    // The matrix: nine longs, the first two rows' first two and the third row's first two 16.16.
    let fixed = |k: usize| -> Result<f64> { Ok(be32(data, 2 + 4 * k)? as i32 as f64 / 65536.0) };
    let (sx, sy, tx, ty) = (fixed(0)?, fixed(4)?, fixed(6)?, fixed(7)?);
    if fixed(1)? != 0.0 || fixed(3)? != 0.0 || sx <= 0.0 || sy <= 0.0 {
        return bad("a QuickTime picture turned or flipped");
    }
    // After the matrix: the matte's size and rectangle, the transfer mode, the source rectangle,
    // the accuracy and the mask's size; then the matte, the mask, the image description and the
    // image's data.
    let (matte, mask) = (be32(data, 38)? as usize, be32(data, 64)? as usize);
    let q = 68usize.saturating_add(matte).saturating_add(mask);
    let desc = slice(data, q, be32(data, q)? as usize)?;
    let at = q + desc.len();
    let end = match be32(desc, 44)? as usize {
        0 => data.len(),
        size => at.saturating_add(size).min(data.len()),
    };
    let pic = crate::quicktime::decode(desc, &data[at..end])?;
    let (dw, dh) = (
        (pic.width as f64 * sx).round() as i64,
        (pic.height as f64 * sy).round() as i64,
    );
    if dw > MAX_DECODE as i64 || dh > MAX_DECODE as i64 {
        return bad(format!("a QuickTime picture drawn {dw}×{dh}"));
    }
    let (left, top) = (
        tx.round() as i64 - frame.left,
        ty.round() as i64 - frame.top,
    );
    for dy in 0..dh {
        for dx in 0..dw {
            let (x, y) = ((dx as f64 / sx) as usize, (dy as f64 / sy) as usize);
            if x < pic.width && y < pic.height {
                let c = pic.at(x, y);
                if c[3] != 0 {
                    img.put(left + dx, top + dy, c);
                }
            }
        }
    }
    Ok(())
}

/// One bitmap or pixel map, drawn where the picture says; returns where the next opcode is, and
/// the rectangle it's drawn into.
fn pixmap(d: &[u8], mut p: usize, op: u16, img: &mut Image, frame: Rect) -> Result<(usize, Rect)> {
    let direct = op >= 0x009A;
    if direct {
        p += 4; // base address
    }
    let rb_raw = be16(d, p)?;
    let rb = (rb_raw & 0x3FFF) as usize;
    let bounds = Rect::read(d, p + 2)?;
    p += 10;
    let (bw, bh) = (bounds.width(), bounds.height());
    if bw <= 0 || bh <= 0 || bw as usize > MAX_DECODE || bh as usize > MAX_DECODE {
        return bad(format!("pixel map of {bw}×{bh}"));
    }
    let (bw, bh) = (bw as usize, bh as usize);
    let is_pixmap = direct || rb_raw & 0x8000 != 0;
    let (mut pack_type, mut pixel_size, mut cmp_count) = (0u16, 1usize, 1usize);
    let mut palette = vec![[0u8, 0, 0, 255]; 256];
    if is_pixmap {
        pack_type = be16(d, p + 2)?;
        pixel_size = be16(d, p + 18)? as usize;
        cmp_count = be16(d, p + 20)? as usize;
        p += 36;
        if !direct {
            let flags = be16(d, p + 4)?;
            let n = be16(d, p + 6)? as usize + 1;
            p += 8;
            for k in 0..n {
                let e = slice(d, p, 8)?;
                p += 8;
                let i = if flags & 0x8000 != 0 {
                    k
                } else {
                    u16::from_be_bytes([e[0], e[1]]) as usize
                };
                if i < 256 {
                    palette[i] = [e[2], e[4], e[6], 255];
                }
            }
        }
    } else {
        palette[0] = [255, 255, 255, 255];
    }
    let src = Rect::read(d, p)?;
    let dst = Rect::read(d, p + 8)?;
    p += 18; // and the transfer mode
    if op & 1 == 1 {
        p += be16(d, p)? as usize; // the mask region
    }
    if !matches!(pixel_size, 1 | 2 | 4 | 8 | 16 | 32) || (direct != (pixel_size >= 16)) {
        return bad(format!("{pixel_size}-bit pixel map"));
    }
    let mut map = Image::new(bw, bh);
    for y in 0..bh {
        let row: Vec<u8> = if rb < 8 || op < 0x0098 || (direct && pack_type == 1) {
            let r = slice(d, p, rb)?.to_vec();
            p += rb;
            r
        } else if direct && pack_type == 2 {
            let r = slice(d, p, bw * 3)?.to_vec();
            p += bw * 3;
            r
        } else {
            let (count, at) = if rb > 250 {
                (be16(d, p)? as usize, 2)
            } else {
                (u8_at(d, p)? as usize, 1)
            };
            let packed = slice(d, p + at, count)?;
            p += at + count;
            match (direct, pixel_size) {
                (true, 16) => unpack_bits(packed, bw, 2),
                (true, _) => unpack_bits(packed, bw * cmp_count, 1),
                _ => unpack_bits(packed, rb, 1),
            }
        };
        for x in 0..bw {
            let c = match (direct, pixel_size) {
                (true, 16) => match row.get(2 * x..2 * x + 2) {
                    Some(v) => rgb555(u16::from_be_bytes([v[0], v[1]])),
                    None => continue,
                },
                (true, _) if rb < 8 || pack_type == 1 => match row.get(4 * x + 1..4 * x + 4) {
                    Some(v) => [v[0], v[1], v[2], 255],
                    None => continue,
                },
                (true, _) if pack_type == 2 => match row.get(3 * x..3 * x + 3) {
                    Some(v) => [v[0], v[1], v[2], 255],
                    None => continue,
                },
                (true, _) => {
                    let o = cmp_count.saturating_sub(3) * bw + x;
                    match (row.get(o), row.get(o + bw), row.get(o + 2 * bw)) {
                        (Some(&r), Some(&g), Some(&b)) => [r, g, b, 255],
                        _ => continue,
                    }
                }
                _ => {
                    let bit = x * pixel_size;
                    match row.get(bit >> 3) {
                        Some(&byte) => {
                            let i = (byte >> (8 - pixel_size - (bit & 7)))
                                & ((1u16 << pixel_size) - 1) as u8;
                            palette[i as usize]
                        }
                        None => continue,
                    }
                }
            };
            map.put(x as i64, y as i64, c);
        }
    }
    // Copy the source rectangle to the destination one (stretched if they differ, as QuickDraw
    // does), in the picture's frame.
    let (sw, sh, dw, dh) = (src.width(), src.height(), dst.width(), dst.height());
    if sw > 0 && sh > 0 && dw > 0 && dh > 0 && dw <= MAX_DECODE as i64 && dh <= MAX_DECODE as i64 {
        for dy in 0..dh {
            for dx in 0..dw {
                let sx = src.left + dx * sw / dw - bounds.left;
                let sy = src.top + dy * sh / dh - bounds.top;
                if sx >= 0 && sy >= 0 && (sx as usize) < bw && (sy as usize) < bh {
                    let c = map.at(sx as usize, sy as usize);
                    img.put(dst.left + dx - frame.left, dst.top + dy - frame.top, c);
                }
            }
        }
    }
    Ok((p, dst))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn token(op: u32, n: u32) -> [u8; 4] {
        ((op << 24) | n).to_be_bytes()
    }

    fn header(w: i16, h: i16, depth: i16) -> Vec<u8> {
        let mut d = Vec::new();
        for v in [w, h, depth, 0, 1, 0, 0, 0] {
            d.extend(v.to_be_bytes());
        }
        d
    }

    #[test]
    fn sprites_16_and_8_bit() {
        // 3×2: a red pixel, a transparent one, a blue one; then a run of two greens.
        let mut d = header(3, 2, 16);
        d.extend(token(1, 0));
        d.extend(token(2, 2));
        d.extend([0x7C, 0x00, 0, 0]);
        d.extend(token(3, 2));
        d.extend(token(2, 2));
        d.extend([0x00, 0x1F, 0, 0]);
        d.extend(token(1, 0));
        d.extend(token(4, 4));
        d.extend([0x03, 0xE0, 0x03, 0xE0]);
        d.extend(token(0, 0));
        let img = sprite_frame(&d).unwrap();
        assert_eq!(img.at(0, 0), [255, 0, 0, 255]);
        assert_eq!(img.at(1, 0), [0, 0, 0, 0]);
        assert_eq!(img.at(2, 0), [0, 0, 255, 255]);
        assert_eq!(img.at(0, 1), [0, 255, 0, 255]);
        assert_eq!(img.at(1, 1), [0, 255, 0, 255]);
        assert_eq!(img.at(2, 1), [0, 0, 0, 0]);

        let mut d = header(2, 1, 8);
        d.extend(token(1, 0));
        d.extend(token(2, 2));
        d.extend([0, 215, 0, 0]);
        d.extend(token(0, 0));
        let img = sprite_frame(&d).unwrap();
        assert_eq!(img.at(0, 0), [255, 255, 255, 255]);
        assert_eq!(img.at(1, 0), [0xEE, 0, 0, 255]);
        assert_eq!(mac_colour(255), [0, 0, 0, 255]);
        assert_eq!(mac_colour(214), [0, 0, 0x33, 255]);
        assert_eq!(mac_colour(254), [0x11, 0x11, 0x11, 255]);
    }

    /// A 2×2 picture of one 8-bit PackBitsRect, the way ResEdit and Photoshop wrote them.
    #[test]
    fn packbits_picture() {
        let mut d = vec![0, 0];
        for v in [0i16, 0, 2, 2] {
            d.extend(v.to_be_bytes());
        }
        d.extend([0x00, 0x11, 0x02, 0xFF, 0x0C, 0x00]);
        d.extend([0; 24]);
        d.extend([0x00, 0x1E]); // DefHilite
        d.extend([0x00, 0x01, 0x00, 0x0A, 0, 0, 0, 0, 0, 2, 0, 2]); // clip region
        d.extend([0x00, 0x98]);
        d.extend((0x8000u16 | 8).to_be_bytes()); // rowBytes 8: packed
        for v in [0i16, 0, 2, 2] {
            d.extend(v.to_be_bytes());
        }
        d.extend([
            0, 0, 0, 0, 0, 0, 0, 0, 0, 72, 0, 0, 0, 72, 0, 0, 0, 0, 0, 8, 0, 1, 0, 8,
        ]);
        d.extend([0; 12]);
        d.extend([0, 0, 0, 0, 0x80, 0x00, 0, 1]); // colour table: two colours, by position
        d.extend([0, 0, 0xFF, 0xFF, 0, 0, 0, 0]); // red
        d.extend([0, 1, 0, 0, 0, 0, 0xFF, 0xFF]); // blue
        for v in [0i16, 0, 2, 2, 0, 0, 2, 2, 0] {
            d.extend(v.to_be_bytes());
        }
        for _ in 0..2 {
            d.extend([5, 0x01, 0x00, 0x00, 0xFB, 0x01]); // two literal 0s, then a run of six 1s
        }
        d.extend([0x00, 0xFF]);
        let img = pict(&d).unwrap();
        assert_eq!((img.width, img.height), (2, 2));
        assert_eq!(img.at(0, 0), [255, 0, 0, 255]);
        assert_eq!(img.at(1, 1), [255, 0, 0, 255]);
        // Without its end marker it ends where the marker would be; cut short in its pixels, it
        // doesn't read.
        assert_eq!(pict(&d[..d.len() - 2]).unwrap(), img);
        assert!(pict(&d[..d.len() - 4]).is_err());
    }

    /// Pictures written as Nova's own read back as they were: rows packed with 1- and 2-byte
    /// counts, runs and noise, and transparent drawn black.
    #[test]
    fn encoded_picture_reads_back() {
        for (w, h) in [(5usize, 3usize), (300, 4), (1, 2)] {
            let mut img = Image::new(w, h);
            for y in 0..h {
                for x in 0..w {
                    let c = if x < w / 2 {
                        [10, 20, 30, 255]
                    } else {
                        [(x * 7 + y) as u8, (x * 13) as u8, (y * 50) as u8, 255]
                    };
                    img.put(x as i64, y as i64, c);
                }
            }
            img.put(0, 0, [0, 0, 0, 0]);
            let d = encode_pict(&img).unwrap();
            assert_eq!(
                &d[2..10],
                &[0, 0, 0, 0, 0, h as u8, (w >> 8) as u8, w as u8]
            );
            let (back, layout) = pict_layout(&d).unwrap();
            assert!(!layout.quicktime);
            assert_eq!(layout.clips, vec![44]);
            let mut want = img.clone();
            want.put(0, 0, [0, 0, 0, 255]);
            assert_eq!(back, want, "{w}×{h}");
        }
        assert!(encode_pict(&Image::new(4096, 1)).is_none());
        // A band 20 rows tall in a frame and clip of 30, as a picture cut into bands draws its
        // first: short. With the clip running past the frame instead it isn't, as the clip's cut.
        let mut d = encode_pict(&Image::new(4, 20)).unwrap();
        assert!(!pict_layout(&d).unwrap().1.short_bands);
        d[48..50].copy_from_slice(&30i16.to_be_bytes());
        assert!(!pict_layout(&d).unwrap().1.short_bands);
        d[6..8].copy_from_slice(&30i16.to_be_bytes());
        assert!(pict_layout(&d).unwrap().1.short_bands);
        let long: Vec<u8> = (0..400)
            .map(|i| if i < 200 { 7 } else { (i % 3) as u8 })
            .collect();
        assert_eq!(unpack_bits(&pack_bits(&long), long.len(), 1), long);
    }

    #[test]
    fn version_1_bitmap() {
        let mut d = vec![0, 0];
        for v in [0i16, 0, 2, 8] {
            d.extend(v.to_be_bytes());
        }
        d.extend([0x11, 0x01, 0xA0, 0x00, 0x82]); // version 1, a short comment
        d.push(0x98); // PackBitsRect, a bitmap: rowBytes 1, so its rows aren't packed
        d.extend(1u16.to_be_bytes());
        for v in [0i16, 0, 2, 8, 0, 0, 2, 8, 0, 0, 2, 8, 0] {
            d.extend(v.to_be_bytes());
        }
        d.extend([0b1000_0001, 0b0111_1110, 0xFF]);
        let img = pict(&d).unwrap();
        assert_eq!((img.width, img.height), (8, 2));
        assert_eq!(img.at(0, 0), [0, 0, 0, 255]);
        assert_eq!(img.at(1, 0), [255, 255, 255, 255]);
        assert_eq!(img.at(0, 1), [255, 255, 255, 255]);
        assert_eq!(img.at(6, 1), [0, 0, 0, 255]);
    }

    #[test]
    fn fit_trim_and_png() {
        let mut img = Image::new(4, 2);
        img.put(0, 0, [255, 0, 0, 255]);
        img.put(1, 0, [255, 0, 0, 255]);
        img.put(0, 1, [0, 0, 255, 255]);
        img.put(1, 1, [0, 0, 255, 255]);
        let small = img.fit(2);
        assert_eq!((small.width, small.height), (2, 1));
        assert_eq!(small.at(0, 0), [128, 0, 128, 255]);
        assert_eq!(small.at(1, 0), [0, 0, 0, 0]);
        assert_eq!(img.trim().width, 2);
        assert_eq!(img.colours(10), 2);
        let png = img.png();
        assert_eq!(&png[..8], b"\x89PNG\r\n\x1a\n");
        assert_eq!(png, img.png());
        assert_eq!(&png[12..16], b"IHDR");
        assert_eq!(png[25], 3); // a palette
    }

    #[test]
    fn rled_round_trip() {
        let mut img = Image::new(5, 3);
        img.put(1, 0, [0xF8, 0x00, 0x08, 255]);
        img.put(2, 0, [0x08, 0xF8, 0x00, 255]);
        img.put(4, 2, [0xFF, 0xFF, 0xFF, 255]);
        let mut second = Image::new(5, 3);
        second.put(0, 2, [0x10, 0x20, 0x30, 255]);
        let d = encode_rled(&[img.clone(), second.clone()]);
        assert_eq!(&d[..10], &[0, 5, 0, 3, 0, 16, 0, 0, 0, 2]);
        let back = sprite_frames(&d).unwrap();
        assert_eq!(back.len(), 2);
        assert_eq!(sprite_frame(&d).unwrap().rgba, back[0].rgba);
        for (img, back) in [(&img, &back[0]), (&second, &back[1])] {
            assert_eq!((back.width, back.height), (5, 3));
            for y in 0..3 {
                for x in 0..5 {
                    let (a, b) = (img.at(x, y), back.at(x, y));
                    assert_eq!(a[3] >= 128, b[3] == 255, "alpha at {x},{y}");
                    if a[3] >= 128 {
                        for c in 0..3 {
                            assert_eq!(a[c] >> 3, b[c] >> 3, "colour at {x},{y}");
                        }
                    }
                }
            }
        }
    }

    /// A version 2 picture's start: its frame, the version and the header.
    fn picture(w: i16, h: i16) -> Vec<u8> {
        let mut d = vec![0, 0];
        for v in [0i16, 0, h, w] {
            d.extend(v.to_be_bytes());
        }
        d.extend([0x00, 0x11, 0x02, 0xFF, 0x0C, 0x00]);
        d.extend([0; 24]);
        d
    }

    /// A mask drawn the way some plug-ins' are: the coordinates moved, an oval painted in the
    /// background colour, and a rectangle framed around it.
    #[test]
    fn drawn_shapes() {
        let mut d = picture(10, 10);
        d.extend([0x00, 0x1B, 0, 0, 0, 0, 0, 0]); // background black
        d.extend([0x00, 0x0C, 0, 10, 0, 0]); // coordinates moved 10 right
        d.extend([0x00, 0x01, 0x00, 0x0A, 0, 0, 0, 10, 0, 10, 0, 20]); // clip to the frame
        d.extend([0x00, 0x09, 0, 0, 0, 0, 0, 0, 0, 0]); // the pen all background
        d.extend([0x00, 0x51, 0, 0, 0, 10, 0, 8, 0, 18]); // paintOval
        d.extend([0x00, 0x1A, 0xFF, 0xFF, 0, 0, 0, 0]); // foreground red
        d.extend([0x00, 0x09, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF]); // all foreground
        d.extend([0x00, 0x38, 0x00, 0xFF]); // frameSameRect, the end
        let img = pict(&d).unwrap();
        assert_eq!(img.at(4, 4), [0, 0, 0, 255]);
        assert_eq!(
            (img.at(0, 0), img.at(7, 3)),
            ([255, 0, 0, 255], [255, 0, 0, 255])
        );
        assert_eq!(img.at(9, 9), [0, 0, 0, 0]);
    }

    /// A QuickTime image, uncompressed, drawn one pixel right of the frame's corner.
    #[test]
    fn quicktime_picture() {
        let mut d = picture(3, 1);
        let mut q = vec![0, 0];
        for m in [0x10000u32, 0, 0, 0, 0x10000, 0, 0x10000, 0, 0x4000_0000] {
            q.extend(m.to_be_bytes());
        }
        q.extend([0; 30]); // the matte, transfer mode, source, accuracy and mask
        let mut desc = vec![0u8; 86];
        desc[0..4].copy_from_slice(&86u32.to_be_bytes());
        desc[4..8].copy_from_slice(b"raw ");
        desc[32..36].copy_from_slice(&[0, 2, 0, 1]);
        desc[44..48].copy_from_slice(&6u32.to_be_bytes());
        desc[82..86].copy_from_slice(&[0, 24, 0xFF, 0xFF]);
        q.extend(desc);
        q.extend([255, 0, 0, 0, 0, 255]);
        d.extend([0x82, 0x00]);
        d.extend((q.len() as u32).to_be_bytes());
        d.extend(q);
        // QuickTime's message to readers without it: a 1-bit bitmap over the whole frame.
        d.extend([0x00, 0x90, 0x00, 0x02]);
        for r in [[0i16, 0, 1, 16], [0, 0, 1, 3], [0, 0, 1, 3]] {
            for v in r {
                d.extend(v.to_be_bytes());
            }
        }
        d.extend([0x00, 0x00, 0xFF, 0xFF, 0x00, 0xFF]);
        let img = pict(&d).unwrap();
        assert_eq!(img.at(0, 0), [0, 0, 0, 0]);
        assert_eq!(
            (img.at(1, 0), img.at(2, 0)),
            ([255, 0, 0, 255], [0, 0, 255, 255])
        );
    }
}
