//! AppleSingle and AppleDouble (Apple, 1990): a header and a list of entries. macOS writes an
//! AppleDouble file (`._name`, often under `__MACOSX/` in a zip) to carry a file's resource fork
//! and Finder info.

use crate::bytes::{be16, be32, slice};
use crate::macroman;
use crate::resource::{MacFile, OsType};
use crate::{Result, bad};

pub const SINGLE_MAGIC: u32 = 0x0005_1600;
pub const DOUBLE_MAGIC: u32 = 0x0005_1607;

const DATA_FORK: u32 = 1;
const RESOURCE_FORK: u32 = 2;
const REAL_NAME: u32 = 3;
const FINDER_INFO: u32 = 9;

pub fn is_apple_double(d: &[u8]) -> bool {
    be32(d, 0).ok() == Some(DOUBLE_MAGIC)
}

pub fn is_apple_single(d: &[u8]) -> bool {
    be32(d, 0).ok() == Some(SINGLE_MAGIC)
}

#[derive(Clone, Debug, Default)]
pub struct AppleFile {
    pub data: Option<Vec<u8>>,
    pub rsrc: Vec<u8>,
    pub real_name: Option<String>,
    pub file_type: Option<OsType>,
    pub creator: Option<OsType>,
}

impl AppleFile {
    /// Puts this file's fork and Finder info onto `f` (the AppleDouble's companion data file).
    pub fn apply_to(self, f: &mut MacFile) {
        if !self.rsrc.is_empty() {
            f.rsrc = self.rsrc;
        }
        if self.file_type.is_some() {
            f.file_type = self.file_type;
            f.creator = self.creator;
        }
        if let Some(d) = self.data
            && f.data.is_empty()
        {
            f.data = d;
        }
    }
}

pub fn read(d: &[u8]) -> Result<AppleFile> {
    let magic = be32(d, 0)?;
    if magic != SINGLE_MAGIC && magic != DOUBLE_MAGIC {
        return bad("not AppleSingle or AppleDouble");
    }
    let count = be16(d, 24)? as usize;
    let mut out = AppleFile::default();
    for i in 0..count {
        let at = 26 + 12 * i;
        let id = be32(d, at)?;
        let off = be32(d, at + 4)? as usize;
        let len = be32(d, at + 8)? as usize;
        let body = slice(d, off, len)?;
        match id {
            DATA_FORK => out.data = Some(body.to_vec()),
            RESOURCE_FORK => out.rsrc = body.to_vec(),
            REAL_NAME => out.real_name = Some(macroman::decode(body)),
            FINDER_INFO if body.len() >= 8 => {
                let t = OsType(body[0..4].try_into().unwrap());
                let c = OsType(body[4..8].try_into().unwrap());
                if t.0 != [0; 4] || c.0 != [0; 4] {
                    out.file_type = Some(t);
                    out.creator = Some(c);
                }
            }
            _ => {}
        }
    }
    Ok(out)
}

/// An AppleDouble file carrying `f`'s resource fork and Finder type and creator (not its data).
pub fn write_double(f: &MacFile) -> Vec<u8> {
    let mut finder = [0u8; 32];
    finder[0..4].copy_from_slice(&f.file_type.unwrap_or_default().0);
    finder[4..8].copy_from_slice(&f.creator.unwrap_or_default().0);
    let header = 26 + 12 * 2;
    let mut out = Vec::new();
    out.extend_from_slice(&DOUBLE_MAGIC.to_be_bytes());
    out.extend_from_slice(&0x0002_0000u32.to_be_bytes());
    out.extend_from_slice(&[0; 16]);
    out.extend_from_slice(&2u16.to_be_bytes());
    for (id, off, len) in [
        (FINDER_INFO, header, 32),
        (RESOURCE_FORK, header + 32, f.rsrc.len()),
    ] {
        out.extend_from_slice(&id.to_be_bytes());
        out.extend_from_slice(&(off as u32).to_be_bytes());
        out.extend_from_slice(&(len as u32).to_be_bytes());
    }
    out.extend_from_slice(&finder);
    out.extend_from_slice(&f.rsrc);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trip() {
        let f = MacFile {
            name: "Desc Fixer".into(),
            file_type: OsType::parse("Npïf"),
            creator: OsType::parse("Növä"),
            data: vec![],
            rsrc: vec![1, 2, 3],
        };
        let ad = write_double(&f);
        assert!(is_apple_double(&ad));
        let back = read(&ad).unwrap();
        assert_eq!(back.rsrc, vec![1, 2, 3]);
        assert_eq!(back.file_type, OsType::parse("Npïf"));
        assert_eq!(back.creator, OsType::parse("Növä"));
    }
}
