//! MacBinary I, II and III: a 128-byte header, then the data fork and the resource fork, each padded
//! to a multiple of 128 bytes.
//!
//! Header: old version (0) at 0, name length at 1, name at 2..65, type at 65, creator at 69, a zero
//! byte at 74 and 82, data fork length at 83, resource fork length at 87, secondary header length at
//! 120, and (II and III) a CRC of bytes 0..124 at 124. III adds `mBIN` at 102. II and III put their
//! version (129, 130) at 122 and the version needed to read them at 123.

use crate::bytes::{be16, be32, slice};
use crate::crc::crc16_xmodem;
use crate::macroman;
use crate::resource::{MacFile, OsType};
use crate::{Result, bad};

fn pad128(n: usize) -> usize {
    n.div_ceil(128) * 128
}

/// Whether the bytes are MacBinary. MacBinary has no magic number, so this checks what a header
/// must hold: II and III by their CRC, I by its zero bytes and lengths that fit the file.
pub fn detect(d: &[u8]) -> bool {
    if d.len() < 128 || d[0] != 0 || d[74] != 0 || d[82] != 0 {
        return false;
    }
    let name_len = d[1] as usize;
    if name_len == 0 || name_len > 63 {
        return false;
    }
    if d[2..2 + name_len].iter().any(|&c| c < 0x20 && c != 0x0D) {
        return false;
    }
    let data_len = be32(d, 83).unwrap() as usize;
    let rsrc_len = be32(d, 87).unwrap() as usize;
    if data_len > 0x7FFF_FFFF || rsrc_len > 0x7FFF_FFFF {
        return false;
    }
    let sec = be16(d, 120).unwrap() as usize;
    let start = 128 + pad128(sec);
    let need = if rsrc_len > 0 {
        start + pad128(data_len) + rsrc_len
    } else {
        start + data_len
    };
    if need > d.len() {
        return false;
    }
    if crc16_xmodem(&d[0..124]) == be16(d, 124).unwrap() {
        return true;
    }
    // Some Mac tools wrote a wrong CRC. Their headers still say MacBinary III (`mBIN`) or give
    // II's version bytes (129 or 130).
    if &d[102..106] == b"mBIN" || (matches!(d[122], 129 | 130) && matches!(d[123], 129 | 130)) {
        return true;
    }
    // MacBinary I: bytes 99..128 are zero.
    d[99..128].iter().all(|&b| b == 0)
}

pub fn read(d: &[u8]) -> Result<MacFile> {
    if !detect(d) {
        return bad("not MacBinary");
    }
    let name = macroman::decode(&d[2..2 + d[1] as usize]);
    let file_type = OsType(d[65..69].try_into().unwrap());
    let creator = OsType(d[69..73].try_into().unwrap());
    let data_len = be32(d, 83)? as usize;
    let rsrc_len = be32(d, 87)? as usize;
    let sec = be16(d, 120)? as usize;
    let data_at = 128 + pad128(sec);
    let data = slice(d, data_at, data_len)?.to_vec();
    let rsrc = if rsrc_len == 0 {
        Vec::new()
    } else {
        slice(d, data_at + pad128(data_len), rsrc_len)?.to_vec()
    };
    let unset = |t: OsType| if t.0 == [0; 4] { None } else { Some(t) };
    Ok(MacFile {
        name,
        file_type: unset(file_type),
        creator: unset(creator),
        data,
        rsrc,
    })
}

/// MacBinary III.
pub fn write(f: &MacFile) -> Vec<u8> {
    let mut h = [0u8; 128];
    let name = macroman::encode_lossy(&f.name);
    let len = name.len().min(63);
    h[1] = len as u8;
    h[2..2 + len].copy_from_slice(&name[..len]);
    h[65..69].copy_from_slice(&f.file_type.unwrap_or_default().0);
    h[69..73].copy_from_slice(&f.creator.unwrap_or_default().0);
    h[83..87].copy_from_slice(&(f.data.len() as u32).to_be_bytes());
    h[87..91].copy_from_slice(&(f.rsrc.len() as u32).to_be_bytes());
    h[102..106].copy_from_slice(b"mBIN");
    h[122] = 130;
    h[123] = 129;
    let crc = crc16_xmodem(&h[0..124]);
    h[124..126].copy_from_slice(&crc.to_be_bytes());
    let mut out = h.to_vec();
    out.extend_from_slice(&f.data);
    out.resize(128 + pad128(f.data.len()), 0);
    out.extend_from_slice(&f.rsrc);
    out.resize(128 + pad128(f.data.len()) + pad128(f.rsrc.len()), 0);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trip() {
        let f = MacFile {
            name: "Arpia Ships".into(),
            file_type: OsType::parse("Npïf"),
            creator: OsType::parse("Növä"),
            data: vec![5; 129],
            rsrc: vec![6; 300],
        };
        let mb = write(&f);
        assert!(detect(&mb));
        assert_eq!(read(&mb).unwrap(), f);
    }

    #[test]
    fn wrong_crc_but_macbinary_iii() {
        let f = MacFile {
            name: "Disablo Beam".into(),
            rsrc: vec![1; 200],
            ..Default::default()
        };
        let mut mb = write(&f);
        mb[124] ^= 0xFF;
        assert!(detect(&mb));
        assert_eq!(read(&mb).unwrap().rsrc, f.rsrc);
    }

    #[test]
    fn not_macbinary() {
        assert!(!detect(&[0u8; 200]));
        assert!(!detect(b"BRGR and some more text to pad this out past one hundred and twenty-eight bytes, which is the size of a header........."));
    }
}
