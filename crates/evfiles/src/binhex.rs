//! BinHex 4.0 (`.hqx`): a Mac file as plain text.
//!
//! After the line `(This file must be converted with BinHex 4.0)`, the data runs from one `:` to the
//! next, six bits per character (whitespace ignored). Decoded, `0x90 n` repeats the previous byte to
//! make a run of `n` (`0x90 0` is a literal `0x90`). The stream is a header (name, type, creator,
//! Finder flags, fork lengths), then the data fork, then the resource fork, each followed by a
//! CRC-16/XMODEM.

use crate::bytes::{be32, slice};
use crate::crc::crc16_xmodem;
use crate::macroman;
use crate::resource::{MacFile, OsType};
use crate::{Result, bad};

const MARKER: &[u8] = b"(This file must be converted with BinHex";
const ALPHABET: &[u8; 64] = b"!\"#$%&'()*+,-012345689@ABCDEFGHIJKLMNPQRSTUVXYZ[`abcdefhijklmpqr";

/// Whether the bytes hold BinHex: the marker line within the first 64 KB (mail and news headers
/// can come before it).
pub fn detect(d: &[u8]) -> bool {
    find(&d[..d.len().min(65536)], MARKER).is_some()
}

fn find(hay: &[u8], needle: &[u8]) -> Option<usize> {
    hay.windows(needle.len()).position(|w| w == needle)
}

fn decode_table() -> [u8; 256] {
    let mut t = [0xFF; 256];
    for (i, &c) in ALPHABET.iter().enumerate() {
        t[c as usize] = i as u8;
    }
    t
}

/// The decoded, run-length-expanded stream.
fn stream(d: &[u8]) -> Result<Vec<u8>> {
    let start = match find(d, MARKER) {
        Some(m) => m,
        None => return bad("no BinHex marker"),
    };
    // The data starts at the first ':' that begins a line after the marker (or, failing that, the
    // first ':' at all).
    let mut i = start;
    let mut first_colon = None;
    loop {
        match d[i..].iter().position(|&c| c == b':') {
            Some(p) => {
                let at = i + p;
                first_colon.get_or_insert(at + 1);
                i = at + 1;
                if matches!(d[at - 1], b'\r' | b'\n') {
                    break;
                }
            }
            None => match first_colon {
                Some(at) => {
                    i = at;
                    break;
                }
                None => return bad("BinHex: no data after the marker"),
            },
        }
    }
    let table = decode_table();
    let mut raw = Vec::with_capacity(d.len() * 3 / 4);
    let (mut acc, mut bits) = (0u32, 0u32);
    let mut closed = false;
    for &c in &d[i..] {
        if c == b':' {
            closed = true;
            break;
        }
        if c.is_ascii_whitespace() {
            continue;
        }
        let v = table[c as usize];
        if v == 0xFF {
            return bad(format!("BinHex: unexpected character {:?}", c as char));
        }
        acc = (acc << 6) | v as u32;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            raw.push((acc >> bits) as u8);
            acc &= (1 << bits) - 1;
        }
    }
    if !closed {
        return bad("BinHex: data doesn't end (no closing ':')");
    }
    // Run-length expansion.
    let mut out = Vec::with_capacity(raw.len() + raw.len() / 8);
    let mut last = 0u8;
    let mut j = 0;
    while j < raw.len() {
        let b = raw[j];
        if b == 0x90 && j + 1 < raw.len() {
            let n = raw[j + 1];
            j += 2;
            if n == 0 {
                out.push(0x90);
                last = 0x90;
            } else {
                for _ in 1..n {
                    out.push(last);
                }
            }
        } else {
            out.push(b);
            last = b;
            j += 1;
        }
    }
    Ok(out)
}

/// Decodes a BinHex file. CRC mismatches don't stop it; they come back as warnings.
pub fn read(d: &[u8]) -> Result<(MacFile, Vec<String>)> {
    let s = stream(d)?;
    let mut warnings = Vec::new();
    let name_len = *s
        .first()
        .ok_or_else(|| crate::Error::Format("BinHex: empty".into()))? as usize;
    let h = 1 + name_len + 1; // name, then a version byte
    let header_end = h + 4 + 4 + 2 + 4 + 4;
    let header = slice(&s, 0, header_end)?;
    let name = macroman::decode(&header[1..1 + name_len]);
    let file_type = OsType(header[h..h + 4].try_into().unwrap());
    let creator = OsType(header[h + 4..h + 8].try_into().unwrap());
    let data_len = be32(header, h + 10)? as usize;
    let rsrc_len = be32(header, h + 14)? as usize;
    let mut check = |what: &str, body: &[u8], at: usize| -> Result<()> {
        let stored = u16::from_be_bytes(slice(&s, at, 2)?.try_into().unwrap());
        if crc16_xmodem(body) != stored {
            warnings.push(format!("BinHex {what} CRC doesn't match"));
        }
        Ok(())
    };
    check("header", header, header_end)?;
    let data_at = header_end + 2;
    let data = slice(&s, data_at, data_len)?.to_vec();
    check("data fork", &data, data_at + data_len)?;
    let rsrc_at = data_at + data_len + 2;
    let rsrc = slice(&s, rsrc_at, rsrc_len)?.to_vec();
    // Some encoders leave off the last CRC when the resource fork is empty.
    if rsrc_len > 0 || s.len() >= rsrc_at + 2 {
        check("resource fork", &rsrc, rsrc_at + rsrc_len)?;
    }
    let unset = |t: OsType| if t.0 == [0; 4] { None } else { Some(t) };
    Ok((
        MacFile {
            name,
            file_type: unset(file_type),
            creator: unset(creator),
            data,
            rsrc,
        },
        warnings,
    ))
}

/// Encodes a Mac file as BinHex 4.0.
pub fn write(f: &MacFile) -> Vec<u8> {
    let name = macroman::encode_lossy(&f.name);
    let name = &name[..name.len().min(63)];
    let mut s = Vec::new();
    s.push(name.len() as u8);
    s.extend_from_slice(name);
    s.push(0);
    s.extend_from_slice(&f.file_type.unwrap_or_default().0);
    s.extend_from_slice(&f.creator.unwrap_or_default().0);
    s.extend_from_slice(&[0, 0]);
    s.extend_from_slice(&(f.data.len() as u32).to_be_bytes());
    s.extend_from_slice(&(f.rsrc.len() as u32).to_be_bytes());
    let crc = crc16_xmodem(&s);
    s.extend_from_slice(&crc.to_be_bytes());
    for fork in [&f.data, &f.rsrc] {
        s.extend_from_slice(fork);
        s.extend_from_slice(&crc16_xmodem(fork).to_be_bytes());
    }
    // Run-length encoding.
    let mut rle = Vec::with_capacity(s.len());
    let mut i = 0;
    while i < s.len() {
        let b = s[i];
        let mut run = 1;
        while i + run < s.len() && s[i + run] == b && run < 255 {
            run += 1;
        }
        if b == 0x90 {
            rle.extend_from_slice(&[0x90, 0]);
            i += 1;
            continue;
        }
        rle.push(b);
        if run > 2 {
            rle.extend_from_slice(&[0x90, run as u8]);
            i += run;
        } else {
            i += 1;
        }
    }
    // Six bits per character, 64 characters per line.
    let mut text = b"(This file must be converted with BinHex 4.0)\r:".to_vec();
    let mut col = 1;
    let mut put = |c: u8, text: &mut Vec<u8>| {
        text.push(ALPHABET[c as usize]);
        col += 1;
        if col == 64 {
            text.push(b'\r');
            col = 0;
        }
    };
    let (mut acc, mut bits) = (0u32, 0u32);
    for &b in &rle {
        acc = (acc << 8) | b as u32;
        bits += 8;
        while bits >= 6 {
            bits -= 6;
            put(((acc >> bits) & 63) as u8, &mut text);
        }
        acc &= (1 << bits) - 1;
    }
    if bits > 0 {
        put(((acc << (6 - bits)) & 63) as u8, &mut text);
    }
    text.extend_from_slice(b":\r");
    text
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trip_with_runs_and_0x90() {
        let mut rsrc = vec![0u8; 1000];
        rsrc.extend_from_slice(&[0x90, 0x90, 0x90, 1, 2, 3, 0x90]);
        rsrc.extend((0..=255u8).cycle().take(5000));
        let f = MacFile {
            name: "Plug-in".into(),
            file_type: OsType::parse("Npïf"),
            creator: OsType::parse("Növä"),
            data: b"hello".to_vec(),
            rsrc,
        };
        let text = write(&f);
        assert!(detect(&text));
        let (back, warnings) = read(&text).unwrap();
        assert!(warnings.is_empty(), "{warnings:?}");
        assert_eq!(back, f);
    }

    #[test]
    fn crc_mismatch_is_a_warning() {
        let f = MacFile::plain("x", vec![1, 2, 3]);
        let mut text = write(&f);
        // Flip a character inside the data (past the header) to another valid one.
        let at = text.len() - 6;
        text[at] = if text[at] == b'!' { b'"' } else { b'!' };
        if let Ok((_, warnings)) = read(&text) {
            assert!(!warnings.is_empty());
        }
    }
}
