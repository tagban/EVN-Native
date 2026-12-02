//! QuickTime-compressed pictures (`PICT` opcode 0x8200): the image a QuickTime compressor left in
//! a picture, decoded. Plug-in makers saved sprite sheets, masks and pictures this way from their
//! paint programs, with "QuickTime compression" picked when saving.
//!
//! The codecs read are those the add-on archives hold: Photo JPEG (`jpeg`), Animation (`rle `),
//! Graphics (`smc `), Video (`rpza`), Planar RGB (`8BPS`), none (`raw `), TIFF (`tiff`,
//! uncompressed or PackBits) and GIF (`gif `). The formats are as Apple's QuickTime File Format
//! documents them and as the MultimediaWiki describes the codecs. JPEG is decoded by the
//! `zune-jpeg` crate, and GIF by the `gif` crate.

use crate::bytes::{be16, be32, slice, u8_at};
use crate::graphics::{Image, mac_colour, rgb555, unpack_bits};
use crate::{Result, bad};

/// Images bigger than this on a side aren't read (as [`crate::graphics`]).
const MAX: usize = 4096;

/// An image description (`ImageDescription`): the codec, the size, the depth and the colours.
struct Desc {
    codec: [u8; 4],
    width: usize,
    height: usize,
    /// Bits a pixel: 1, 2, 4, 8, 16, 24 or 32 (QuickTime's 33 to 40, grey, are given as 1 to 8).
    bits: usize,
    /// For 1 to 8 bits: the colour of each index.
    palette: Vec<[u8; 4]>,
}

/// Decodes one compressed image: its image description, then its data.
pub(crate) fn decode(desc: &[u8], data: &[u8]) -> Result<Image> {
    let d = describe(desc)?;
    let img = match &d.codec {
        b"jpeg" => jpeg(data),
        b"rle " => animation(&d, data),
        b"smc " => graphics_codec(&d, data),
        b"rpza" => video(&d, data),
        b"8BPS" => planar(&d, data),
        b"raw " => raw(&d, data),
        b"tiff" => tiff(data),
        b"gif " => gif(data),
        c => bad(format!(
            "a QuickTime picture in the {} codec",
            String::from_utf8_lossy(c).trim_end()
        )),
    }?;
    if img.width == 0 || img.height == 0 {
        return bad("an empty QuickTime picture");
    }
    Ok(img)
}

fn describe(desc: &[u8]) -> Result<Desc> {
    let codec: [u8; 4] = slice(desc, 4, 4)?.try_into().unwrap();
    let (width, height) = (be16(desc, 32)? as usize, be16(desc, 34)? as usize);
    if width == 0 || height == 0 || width > MAX || height > MAX {
        return bad(format!("a QuickTime picture of {width}×{height}"));
    }
    let depth = be16(desc, 82)? as usize;
    let clut = be16(desc, 84)? as i16;
    let grey = depth > 32;
    let bits = if grey { depth - 32 } else { depth };
    if !matches!(bits, 1 | 2 | 4 | 8 | 16 | 24 | 32) || (grey && bits > 8) {
        return bad(format!("a QuickTime picture {depth} deep"));
    }
    let mut palette = Vec::new();
    if bits <= 8 {
        let n = 1usize << bits;
        palette = if grey {
            // White down to black, as the Mac's grey colour tables go.
            (0..n)
                .map(|i| {
                    let v = (255 - i * 255 / (n - 1)) as u8;
                    [v, v, v, 255]
                })
                .collect()
        } else if clut == 0 {
            // The colour table follows the description: seed, flags, count less one, then each
            // colour as a value and 16-bit red, green and blue, in order.
            let count = be16(desc, 92)? as usize + 1;
            let mut p = vec![[0, 0, 0, 255]; n];
            for (k, c) in p.iter_mut().enumerate().take(count) {
                let e = slice(desc, 94 + 8 * k, 8)?;
                *c = [e[2], e[4], e[6], 255];
            }
            p
        } else if bits == 8 {
            (0..=255).map(mac_colour).collect()
        } else if bits == 1 {
            vec![[255, 255, 255, 255], [0, 0, 0, 255]]
        } else {
            return bad(format!("a QuickTime picture of {bits}-bit colour"));
        };
    }
    Ok(Desc {
        codec,
        width,
        height,
        bits,
        palette,
    })
}

/// Where decoded pixels go: an image of the description's size, transparent where nothing's drawn.
struct Canvas(Image);

impl Canvas {
    fn new(d: &Desc) -> Canvas {
        Canvas(Image::new(d.width, d.height))
    }
    fn set(&mut self, x: usize, y: usize, c: [u8; 4]) {
        let img = &mut self.0;
        if x < img.width && y < img.height {
            let o = (y * img.width + x) * 4;
            img.rgba[o..o + 4].copy_from_slice(&c);
        }
    }
}

/// A pixel of `bits` from a row of them.
fn pixel(d: &Desc, row: &[u8], x: usize) -> [u8; 4] {
    match d.bits {
        32 => [row[4 * x + 1], row[4 * x + 2], row[4 * x + 3], 255],
        24 => [row[3 * x], row[3 * x + 1], row[3 * x + 2], 255],
        16 => rgb555(u16::from_be_bytes([row[2 * x], row[2 * x + 1]])),
        bits => {
            let bit = x * bits;
            let i = (row[bit / 8] >> (8 - bits - bit % 8)) & ((1u16 << bits) - 1) as u8;
            d.palette[i as usize]
        }
    }
}

/// Uncompressed: rows top to bottom, each as long as the data allows.
fn raw(d: &Desc, data: &[u8]) -> Result<Image> {
    let least = (d.width * d.bits).div_ceil(8);
    let row = (data.len() / d.height).max(least);
    let mut c = Canvas::new(d);
    for y in 0..d.height {
        let r = slice(data, y * row, least)?;
        for x in 0..d.width {
            c.set(x, y, pixel(d, r, x));
        }
    }
    Ok(c.0)
}

/// A cursor over compressed data that fails rather than reading past its end.
struct Reader<'a> {
    d: &'a [u8],
    p: usize,
}

impl Reader<'_> {
    fn u8(&mut self) -> Result<u8> {
        self.p += 1;
        u8_at(self.d, self.p - 1)
    }
    fn be16(&mut self) -> Result<u16> {
        self.p += 2;
        be16(self.d, self.p - 2)
    }
    fn be32(&mut self) -> Result<u32> {
        self.p += 4;
        be32(self.d, self.p - 4)
    }
    fn take(&mut self, n: usize) -> Result<&[u8]> {
        self.p += n;
        slice(self.d, self.p - n, n)
    }
}

/// Animation (`rle `): for each line that changes, a skip count and then runs, either repeats of
/// one unit or units copied as they are. A unit is a pixel at 16 bits or more, or four bytes of
/// indices at 8 bits or fewer.
fn animation(d: &Desc, data: &[u8]) -> Result<Image> {
    let mut c = Canvas::new(d);
    if data.len() < 8 {
        return Ok(c.0); // nothing changes
    }
    let mut r = Reader { d: data, p: 4 };
    let header = r.be16()?;
    let (first, lines) = if header & 0x0008 != 0 {
        let first = r.be16()? as usize;
        r.be16()?;
        let lines = r.be16()? as usize;
        r.be16()?;
        (first, lines)
    } else {
        (0, d.height)
    };
    if d.bits == 1 {
        animation_1bit(d, &mut r, &mut c, first, lines)?;
        return Ok(c.0);
    }
    let (unit, per_unit) = match d.bits {
        2 | 4 | 8 => (4, 32 / d.bits),
        16 => (2, 1),
        24 => (3, 1),
        32 => (4, 1),
        _ => return bad(format!("a {}-bit Animation picture", d.bits)),
    };
    let put = |c: &mut Canvas, x: &mut i64, y: usize, u: &[u8]| {
        for k in 0..per_unit {
            if *x >= 0 {
                c.set(*x as usize, y, pixel(d, u, k));
            }
            *x += 1;
        }
    };
    for y in first..(first + lines).min(d.height) {
        let mut x = (r.u8()? as i64 - 1) * per_unit as i64;
        loop {
            let code = r.u8()? as i8;
            match code {
                -1 => break,
                0 => x += (r.u8()? as i64 - 1) * per_unit as i64,
                n if n < 0 => {
                    let u = r.take(unit)?;
                    for _ in 0..-(n as i64) {
                        put(&mut c, &mut x, y, u);
                    }
                }
                n => {
                    for _ in 0..n {
                        let u = r.take(unit)?;
                        put(&mut c, &mut x, y, u);
                    }
                }
            }
        }
    }
    Ok(c.0)
}

/// Animation at 1 bit: pairs of a skip and a code. A skip with its top bit set starts the next line
/// (the rest of it counting 16-pixel steps in), else steps in that many; then the code is -1 for
/// nothing, negative to repeat the next two bytes (16 pixels) that many times, or positive to copy
/// twice that many bytes. A code of 0 ends the image.
fn animation_1bit(
    d: &Desc,
    r: &mut Reader,
    c: &mut Canvas,
    first: usize,
    lines: usize,
) -> Result<()> {
    let put = |c: &mut Canvas, x: &mut i64, y: i64, byte: u8| {
        for k in 0..8 {
            if *x >= 0 && y >= 0 {
                c.set(
                    *x as usize,
                    y as usize,
                    d.palette[(byte >> (7 - k) & 1) as usize],
                );
            }
            *x += 1;
        }
    };
    let (mut y, mut x, mut left) = (first as i64 - 1, 0i64, lines + 1);
    while left > 0 {
        let skip = r.u8()?;
        let code = r.u8()? as i8;
        if code == 0 {
            break;
        }
        if skip & 0x80 != 0 {
            left -= 1;
            y += 1;
            x = 16 * (skip & 0x7F) as i64;
        } else {
            x += 16 * skip as i64;
        }
        match code {
            -1 => {}
            n if n < 0 => {
                let (a, b) = (r.u8()?, r.u8()?);
                for _ in 0..-(n as i64) {
                    put(c, &mut x, y, a);
                    put(c, &mut x, y, b);
                }
            }
            n => {
                for _ in 0..2 * n as usize {
                    let byte = r.u8()?;
                    put(c, &mut x, y, byte);
                }
            }
        }
    }
    Ok(())
}

/// An image in 4×4 blocks, left to right and then down, as the block codecs fill it. Blocks are
/// kept whole (the image's right and bottom edges rounded up to whole blocks) and cut at the end.
struct Blocks {
    across: usize,
    total: usize,
    px: Vec<Option<[u8; 4]>>,
}

impl Blocks {
    fn new(d: &Desc) -> Blocks {
        let (across, down) = (d.width.div_ceil(4), d.height.div_ceil(4));
        Blocks {
            across,
            total: across * down,
            px: vec![None; across * down * 16],
        }
    }
    /// Pixel `k` (0 to 15, row by row) of block `b`.
    fn at(&self, b: usize, k: usize) -> usize {
        let (x, y) = ((b % self.across) * 4 + k % 4, (b / self.across) * 4 + k / 4);
        y * self.across * 4 + x
    }
    fn set(&mut self, b: usize, k: usize, c: [u8; 4]) {
        if b < self.total {
            let i = self.at(b, k);
            self.px[i] = Some(c);
        }
    }
    fn copy(&mut self, from: usize, to: usize) {
        if to < self.total {
            for k in 0..16 {
                let c = self.px[self.at(from, k)];
                let i = self.at(to, k);
                self.px[i] = c;
            }
        }
    }
    fn image(self, d: &Desc) -> Image {
        let mut c = Canvas::new(d);
        let stride = self.across * 4;
        for y in 0..d.height {
            for x in 0..d.width {
                if let Some(px) = self.px[y * stride + x] {
                    c.set(x, y, px);
                }
            }
        }
        c.0
    }
}

/// Graphics (`smc `), 8 bits: each opcode skips blocks, repeats the last block or the last two,
/// fills blocks with one colour, or paints them from 2, 4 or 8 colours (kept in tables, so later
/// blocks can name them again) or from 16 of their own.
fn graphics_codec(d: &Desc, data: &[u8]) -> Result<Image> {
    if d.bits != 8 {
        return bad(format!("a {}-bit Graphics picture", d.bits));
    }
    let mut out = Blocks::new(d);
    let colour = |i: u8| d.palette[i as usize];
    let mut r = Reader { d: data, p: 4 };
    let (mut pairs, mut quads, mut octets) = ([0u8; 512], [0u8; 1024], [0u8; 2048]);
    let (mut pair_at, mut quad_at, mut octet_at) = (0usize, 0usize, 0usize);
    let mut b = 0usize;
    while b < out.total {
        let op = r.u8()?;
        let low = (op & 0x0F) as usize + 1;
        let count = |r: &mut Reader| -> Result<usize> {
            Ok(if op & 0x10 != 0 {
                r.u8()? as usize + 1
            } else {
                low
            })
        };
        match op & 0xF0 {
            0x00 | 0x10 => b += count(&mut r)?,
            0x20 | 0x30 => {
                let n = count(&mut r)?;
                if b == 0 {
                    return bad("a Graphics picture that repeats a block before any");
                }
                let from = b - 1;
                for _ in 0..n {
                    out.copy(from, b);
                    b += 1;
                }
            }
            0x40 | 0x50 => {
                let n = count(&mut r)? * 2;
                if b < 2 {
                    return bad("a Graphics picture that repeats two blocks before any");
                }
                let from = [b - 2, b - 1];
                for k in 0..n {
                    out.copy(from[k % 2], b);
                    b += 1;
                }
            }
            0x60 | 0x70 => {
                let n = count(&mut r)?;
                let c = colour(r.u8()?);
                for _ in 0..n {
                    for k in 0..16 {
                        out.set(b, k, c);
                    }
                    b += 1;
                }
            }
            0x80 | 0x90 => {
                let base = if op & 0xF0 == 0x80 {
                    let at = pair_at * 2;
                    pairs[at..at + 2].copy_from_slice(r.take(2)?);
                    pair_at = (pair_at + 1) % 256;
                    at
                } else {
                    r.u8()? as usize * 2
                };
                for _ in 0..low {
                    let flags = r.be16()?;
                    for k in 0..16 {
                        let i = (flags >> (15 - k)) & 1;
                        out.set(b, k, colour(pairs[base + i as usize]));
                    }
                    b += 1;
                }
            }
            0xA0 | 0xB0 => {
                let base = if op & 0xF0 == 0xA0 {
                    let at = quad_at * 4;
                    quads[at..at + 4].copy_from_slice(r.take(4)?);
                    quad_at = (quad_at + 1) % 256;
                    at
                } else {
                    r.u8()? as usize * 4
                };
                for _ in 0..low {
                    let flags = r.be32()?;
                    for k in 0..16 {
                        let i = (flags >> (30 - 2 * k)) & 3;
                        out.set(b, k, colour(quads[base + i as usize]));
                    }
                    b += 1;
                }
            }
            0xC0 | 0xD0 => {
                let base = if op & 0xF0 == 0xC0 {
                    let at = octet_at * 8;
                    octets[at..at + 8].copy_from_slice(r.take(8)?);
                    octet_at = (octet_at + 1) % 256;
                    at
                } else {
                    r.u8()? as usize * 8
                };
                for _ in 0..low {
                    // Six bytes of 3-bit indices, the top two rows' and the bottom two's
                    // interleaved by nibbles.
                    let (v1, v2, v3) = (r.be16()? as u32, r.be16()? as u32, r.be16()? as u32);
                    let top = ((v1 & 0xFFF0) << 8) | (v2 >> 4);
                    let bottom = ((v3 & 0xFFF0) << 8)
                        | ((v1 & 0x0F) << 8)
                        | ((v2 & 0x0F) << 4)
                        | (v3 & 0x0F);
                    for k in 0..16 {
                        let flags = if k < 8 { top } else { bottom };
                        let i = (flags >> (21 - 3 * (k % 8))) & 7;
                        out.set(b, k, colour(octets[base + i as usize]));
                    }
                    b += 1;
                }
            }
            0xE0 => {
                for _ in 0..low {
                    let px = r.take(16)?;
                    for (k, &i) in px.iter().enumerate() {
                        out.set(b, k, colour(i));
                    }
                    b += 1;
                }
            }
            _ => return bad(format!("Graphics opcode {op:02x}")),
        }
    }
    Ok(out.image(d))
}

/// Video (`rpza`), 16 bits: each opcode skips blocks, fills them with one colour, paints them from
/// four colours (two given and two between them), or gives all sixteen of a block's pixels.
fn video(d: &Desc, data: &[u8]) -> Result<Image> {
    let mut out = Blocks::new(d);
    let mut r = Reader { d: data, p: 4 };
    let mut b = 0usize;
    let mut a = 0u16;
    while b < out.total && r.p < data.len() {
        let mut op = r.u8()?;
        let mut n = (op & 0x1F) as usize + 1;
        if op & 0x80 == 0 {
            // A colour, not an opcode: one block of 16 colours, or of 4 if another colour follows.
            a = (op as u16) << 8 | r.u8()? as u16;
            op = 0;
            if data.get(r.p).is_some_and(|&next| next & 0x80 != 0) {
                op = 0x20;
                n = 1;
            }
        }
        match op & 0xE0 {
            0x80 => b += n,
            0xA0 => {
                let c = rgb555(r.be16()?);
                for _ in 0..n {
                    for k in 0..16 {
                        out.set(b, k, c);
                    }
                    b += 1;
                }
            }
            0xC0 | 0x20 => {
                if op & 0xE0 == 0xC0 {
                    a = r.be16()?;
                }
                let bb = r.be16()?;
                let mix = |wa: u16, wb: u16| -> u16 {
                    let ch =
                        |s: u16| (((wa * ((a >> s) & 31) + wb * ((bb >> s) & 31)) >> 5) & 31) << s;
                    ch(10) | ch(5) | ch(0)
                };
                let four = [bb, mix(11, 21), mix(21, 11), a].map(rgb555);
                for _ in 0..n {
                    for row in 0..4 {
                        let bits = r.u8()?;
                        for col in 0..4 {
                            let i = (bits >> (6 - 2 * col)) & 3;
                            out.set(b, row * 4 + col, four[i as usize]);
                        }
                    }
                    b += 1;
                }
            }
            0x00 => {
                out.set(b, 0, rgb555(a));
                for k in 1..16 {
                    out.set(b, k, rgb555(r.be16()?));
                }
                b += 1;
            }
            _ => return bad(format!("Video opcode {op:02x}")),
        }
    }
    Ok(out.image(d))
}

/// Planar RGB (`8BPS`): each plane (red, green, blue, then alpha, or one of indices) row by row in
/// PackBits, after a table of every row's packed length.
fn planar(d: &Desc, data: &[u8]) -> Result<Image> {
    let planes = match d.bits {
        8 => 1,
        24 => 3,
        32 => 4,
        b => return bad(format!("a {b}-bit Planar RGB picture")),
    };
    let (w, h) = (d.width, d.height);
    let mut chans = vec![vec![0u8; w * h]; planes];
    let mut p = planes * h * 2;
    for (k, chan) in chans.iter_mut().enumerate() {
        for y in 0..h {
            let len = be16(data, (k * h + y) * 2)? as usize;
            let row = unpack_bits(slice(data, p, len)?, w, 1);
            p += len;
            chan[y * w..(y + 1) * w].copy_from_slice(&row);
        }
    }
    let mut c = Canvas::new(d);
    for y in 0..h {
        for x in 0..w {
            let i = y * w + x;
            let px = if planes == 1 {
                d.palette[chans[0][i] as usize]
            } else {
                [chans[0][i], chans[1][i], chans[2][i], 255]
            };
            c.set(x, y, px);
        }
    }
    Ok(c.0)
}

/// Photo JPEG (`jpeg`): a JPEG file as it is.
fn jpeg(data: &[u8]) -> Result<Image> {
    use zune_jpeg::JpegDecoder;
    use zune_jpeg::zune_core::colorspace::ColorSpace;
    use zune_jpeg::zune_core::options::DecoderOptions;
    let options = DecoderOptions::default()
        .jpeg_set_out_colorspace(ColorSpace::RGB)
        .set_max_width(MAX)
        .set_max_height(MAX);
    let mut dec = JpegDecoder::new_with_options(std::io::Cursor::new(data), options);
    let rgb = match dec.decode() {
        Ok(px) => px,
        Err(e) => return bad(format!("a JPEG picture that didn't decode ({e:?})")),
    };
    let Some((w, h)) = dec.dimensions() else {
        return bad("a JPEG picture without a size");
    };
    if rgb.len() < w * h * 3 {
        return bad("a JPEG picture cut short");
    }
    let mut img = Image::new(w, h);
    for (o, i) in img.rgba.chunks_exact_mut(4).zip(rgb.chunks_exact(3)) {
        o.copy_from_slice(&[i[0], i[1], i[2], 255]);
    }
    Ok(img)
}

/// GIF (`gif `): a GIF file as it is, its first image. Its transparent colour stays see-through.
fn gif(data: &[u8]) -> Result<Image> {
    let mut options = gif::DecodeOptions::new();
    options.set_color_output(gif::ColorOutput::RGBA);
    let mut dec = match options.read_info(std::io::Cursor::new(data)) {
        Ok(d) => d,
        Err(e) => return bad(format!("a GIF picture that didn't decode ({e})")),
    };
    let (w, h) = (dec.width() as usize, dec.height() as usize);
    if w == 0 || h == 0 || w > MAX || h > MAX {
        return bad(format!("a GIF picture of {w}×{h}"));
    }
    let frame = match dec.read_next_frame() {
        Ok(Some(f)) => f,
        Ok(None) => return bad("a GIF picture without an image"),
        Err(e) => return bad(format!("a GIF picture that didn't decode ({e})")),
    };
    let (left, top) = (frame.left as usize, frame.top as usize);
    let (fw, fh) = (frame.width as usize, frame.height as usize);
    let mut img = Image::new(w, h);
    for y in 0..fh.min(h.saturating_sub(top)) {
        for x in 0..fw.min(w.saturating_sub(left)) {
            let (i, o) = ((y * fw + x) * 4, ((top + y) * w + left + x) * 4);
            if let Some(px) = frame.buffer.get(i..i + 4) {
                img.rgba[o..o + 4].copy_from_slice(px);
            }
        }
    }
    Ok(img)
}

/// TIFF (`tiff`): a TIFF file as it is. Read here: 8 bits a sample, uncompressed or PackBits, in
/// strips, as RGB, RGBA, grey or indexed colour.
fn tiff(data: &[u8]) -> Result<Image> {
    let little = match slice(data, 0, 2)? {
        b"II" => true,
        b"MM" => false,
        _ => return bad("a TIFF picture without a TIFF header"),
    };
    let w16 = |o: usize| -> Result<u32> {
        let b = slice(data, o, 2)?;
        Ok(if little {
            u16::from_le_bytes([b[0], b[1]])
        } else {
            u16::from_be_bytes([b[0], b[1]])
        } as u32)
    };
    let w32 = |o: usize| -> Result<u32> {
        let b: [u8; 4] = slice(data, o, 4)?.try_into().unwrap();
        Ok(if little {
            u32::from_le_bytes(b)
        } else {
            u32::from_be_bytes(b)
        })
    };
    let ifd = w32(4)? as usize;
    let mut tags = std::collections::HashMap::new();
    for k in 0..w16(ifd)? as usize {
        let e = ifd + 2 + 12 * k;
        let (tag, kind, count) = (w16(e)?, w16(e + 2)?, w32(e + 4)? as usize);
        let size = match kind {
            1 => 1,
            3 => 2,
            4 => 4,
            _ => continue,
        };
        let at = if count * size <= 4 {
            e + 8
        } else {
            w32(e + 8)? as usize
        };
        let mut v = Vec::with_capacity(count.min(4096));
        for i in 0..count.min(1 << 16) {
            v.push(match size {
                1 => u8_at(data, at + i)? as u32,
                2 => w16(at + 2 * i)?,
                _ => w32(at + 4 * i)?,
            });
        }
        tags.insert(tag, v);
    }
    let one = |tag: u32, default: u32| {
        tags.get(&tag)
            .and_then(|v| v.first())
            .copied()
            .unwrap_or(default)
    };
    let (w, h) = (one(256, 0) as usize, one(257, 0) as usize);
    let (bits, packing, look, samples) =
        (one(258, 1), one(259, 1), one(262, 2), one(277, 1) as usize);
    if w == 0 || h == 0 || w > MAX || h > MAX {
        return bad(format!("a TIFF picture of {w}×{h}"));
    }
    if bits != 8 || !matches!(packing, 1 | 32773) || one(284, 1) != 1 || samples == 0 {
        return bad(format!(
            "a TIFF picture of {bits}-bit samples, compression {packing}"
        ));
    }
    let row = w * samples;
    let per_strip = (one(278, h as u32) as usize).clamp(1, h);
    let (offsets, counts) = match (tags.get(&273), tags.get(&279)) {
        (Some(o), Some(c)) => (o, c),
        _ => return bad("a TIFF picture without strips"),
    };
    let mut px = Vec::with_capacity(row * h);
    for (k, (&o, &n)) in offsets.iter().zip(counts).enumerate() {
        let lines = per_strip.min(h.saturating_sub(k * per_strip));
        let strip = slice(data, o as usize, n as usize)?;
        if packing == 1 {
            px.extend_from_slice(&strip[..(lines * row).min(strip.len())]);
        } else {
            px.extend(unpack_bits(strip, lines * row, 1));
        }
    }
    px.resize(row * h, 0);
    let map = tags.get(&320);
    let mut img = Image::new(w, h);
    for (i, o) in img.rgba.chunks_exact_mut(4).enumerate() {
        let s = &px[i * samples..(i + 1) * samples];
        let c = match (look, samples) {
            (2, 3..) => [s[0], s[1], s[2], 255],
            (1, _) => [s[0], s[0], s[0], 255],
            (0, _) => [255 - s[0], 255 - s[0], 255 - s[0], 255],
            (3, _) => match map {
                Some(m) if m.len() >= 768 => {
                    let v = s[0] as usize;
                    [
                        (m[v] >> 8) as u8,
                        (m[256 + v] >> 8) as u8,
                        (m[512 + v] >> 8) as u8,
                        255,
                    ]
                }
                _ => return bad("a TIFF picture of indexed colour without its colours"),
            },
            _ => {
                return bad(format!(
                    "a TIFF picture of photometric {look}, {samples} samples"
                ));
            }
        };
        o.copy_from_slice(&c);
    }
    Ok(img)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// An image description of `codec`, `w` × `h`, `depth` deep, with colour table `clut`.
    fn desc(codec: &[u8; 4], w: u16, h: u16, depth: u16, clut: i16) -> Vec<u8> {
        let mut d = vec![0u8; 86];
        d[0..4].copy_from_slice(&86u32.to_be_bytes());
        d[4..8].copy_from_slice(codec);
        d[32..34].copy_from_slice(&w.to_be_bytes());
        d[34..36].copy_from_slice(&h.to_be_bytes());
        d[82..84].copy_from_slice(&depth.to_be_bytes());
        d[84..86].copy_from_slice(&clut.to_be_bytes());
        d
    }

    fn px(img: &Image, x: usize, y: usize) -> [u8; 4] {
        let o = (y * img.width + x) * 4;
        img.rgba[o..o + 4].try_into().unwrap()
    }

    #[test]
    fn raw_and_animation() {
        // 2×1, 24 bits: red, blue.
        let img = decode(&desc(b"raw ", 2, 1, 24, -1), &[255, 0, 0, 0, 0, 255]).unwrap();
        assert_eq!(
            (px(&img, 0, 0), px(&img, 1, 0)),
            ([255, 0, 0, 255], [0, 0, 255, 255])
        );

        // 3×2, 24 bits: line 1 a run of three greens; line 2 skips one, then copies a red.
        let mut d = vec![0, 0, 0, 0, 0x00, 0x00];
        d.extend([1, 0xFD, 0, 255, 0, 0xFF]);
        d.extend([2, 1, 255, 0, 0, 0xFF]);
        let img = decode(&desc(b"rle ", 3, 2, 24, -1), &d).unwrap();
        assert_eq!(px(&img, 2, 0), [0, 255, 0, 255]);
        assert_eq!(px(&img, 0, 1), [0, 0, 0, 0]);
        assert_eq!(px(&img, 1, 1), [255, 0, 0, 255]);

        // 8 bits: units of four indices, in the Mac's colours.
        let mut d = vec![0, 0, 0, 0, 0x00, 0x00];
        d.extend([1, 1, 0, 215, 255, 35, 0xFF]);
        let img = decode(&desc(b"rle ", 4, 1, 8, 8), &d).unwrap();
        assert_eq!(px(&img, 0, 0), [255, 255, 255, 255]);
        assert_eq!(px(&img, 1, 0), [0xEE, 0, 0, 255]);
        assert_eq!(px(&img, 2, 0), [0, 0, 0, 255]);

        // 1 bit, 16×2: line 1 a run of black and white; line 2 copies a white byte and a black one.
        let mut d = vec![0, 0, 0, 0, 0x00, 0x00];
        d.extend([0x80, 0xFE, 0xFF, 0x00]); // to line 1, a run of two: 8 black, 8 white, again
        d.extend([0x80, 0x01, 0x00, 0xFF]); // to line 2, copy 2 bytes
        d.extend([0x00, 0x00]); // the end
        let img = decode(&desc(b"rle ", 16, 2, 1, 1), &d).unwrap();
        assert_eq!(
            (px(&img, 0, 0), px(&img, 15, 0)),
            ([0, 0, 0, 255], [255; 4])
        );
        assert_eq!((px(&img, 0, 1), px(&img, 8, 1)), ([255; 4], [0, 0, 0, 255]));
    }

    #[test]
    fn block_codecs() {
        // Graphics, 8×4: one block of a single colour, then that block repeated.
        let d = [0xE1, 0, 0, 0, 0x60, 35, 0x20];
        let img = decode(&desc(b"smc ", 8, 4, 8, 8), &d).unwrap();
        assert_eq!(px(&img, 7, 3), mac_colour(35));

        // Graphics, 4×4: two colours by bits, the top row the second colour.
        let d = [0xE1, 0, 0, 0, 0x80, 0, 255, 0xF0, 0x00];
        let img = decode(&desc(b"smc ", 4, 4, 8, 8), &d).unwrap();
        assert_eq!(
            (px(&img, 3, 0), px(&img, 0, 1)),
            ([0, 0, 0, 255], [255, 255, 255, 255])
        );

        // Video, 4×4: four colours from red and blue, the top row red, the rest blue.
        let d = [0xE1, 0, 0, 0, 0xC0, 0x7C, 0x00, 0x00, 0x1F, 0xFF, 0, 0, 0];
        let img = decode(&desc(b"rpza", 4, 4, 16, -1), &d).unwrap();
        assert_eq!(
            (px(&img, 0, 0), px(&img, 3, 3)),
            ([255, 0, 0, 255], [0, 0, 255, 255])
        );
    }

    /// GIF, 2×1: a red pixel and a blue one, by a two-colour palette.
    #[test]
    fn gif_picture() {
        let mut d = b"GIF89a".to_vec();
        d.extend([2, 0, 1, 0, 0x80, 0, 0]); // 2×1, a global palette of two colours
        d.extend([255, 0, 0, 0, 0, 255]);
        d.extend([0x2C, 0, 0, 0, 0, 2, 0, 1, 0, 0]); // the image, all of it
        // LZW of 2 bits: clear (4), 0, 1, end (5), 3 bits each from the low end.
        d.extend([2, 2, 0x44, 0x0A, 0, 0x3B]);
        let img = decode(&desc(b"gif ", 2, 1, 8, -1), &d).unwrap();
        assert_eq!(
            (px(&img, 0, 0), px(&img, 1, 0)),
            ([255, 0, 0, 255], [0, 0, 255, 255])
        );
        assert!(decode(&desc(b"gif ", 2, 1, 8, -1), b"GIF89a").is_err());
    }

    #[test]
    fn planar_and_tiff() {
        // Planar RGB, 2×1: each plane's row packed as two literal bytes.
        let d = [0, 3, 0, 3, 0, 3, 1, 255, 0, 1, 0, 255, 1, 0, 0];
        let img = decode(&desc(b"8BPS", 2, 1, 24, -1), &d).unwrap();
        assert_eq!(
            (px(&img, 0, 0), px(&img, 1, 0)),
            ([255, 0, 0, 255], [0, 255, 0, 255])
        );

        // TIFF, big-endian, 1×1 RGB, uncompressed.
        let mut d = b"MM\0\x2A\0\0\0\x08".to_vec();
        let tags: [(u16, u16, u32); 7] = [
            (256, 3, 1),
            (257, 3, 1),
            (258, 3, 8),
            (262, 3, 2),
            (273, 4, 98),
            (277, 3, 3),
            (279, 4, 3),
        ];
        d.extend((tags.len() as u16).to_be_bytes());
        for (tag, kind, v) in tags {
            d.extend(tag.to_be_bytes());
            d.extend(kind.to_be_bytes());
            d.extend(1u32.to_be_bytes());
            if kind == 3 {
                d.extend((v as u16).to_be_bytes());
                d.extend([0, 0]);
            } else {
                d.extend(v.to_be_bytes());
            }
        }
        d.extend([0, 0, 0, 0]);
        assert_eq!(d.len(), 98);
        d.extend([10, 20, 30]);
        let img = decode(&desc(b"tiff", 1, 1, 24, -1), &d).unwrap();
        assert_eq!(px(&img, 0, 0), [10, 20, 30, 255]);
    }
}
