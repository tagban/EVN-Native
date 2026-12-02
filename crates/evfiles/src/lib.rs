//! EV Nova plug-in files.
//!
//! Reads and writes the files EV Nova plug-ins come in, as described in `docs/plugin-format.md`:
//! - [`rez`]: Nova's Windows `.rez` (Burgerlib's `BRGR` format), read and written.
//! - [`fork`]: the classic Mac resource fork, read and written.
//! - [`applefile`], [`macbinary`], [`binhex`]: the wrappers Mac files travel in.
//! - [`unpack`]: peels zips and those wrappers off a download, down to its files.
//! - [`plugin`]: says what each file is (a Nova plug-in, an EV one, a readme...).
//! - [`evn`]: EVN-Native's `.evn` container with its `plugin.json`.
//! - [`graphics`]: Nova's sprites and pictures decoded, made smaller and written as PNG.
//! - [`port`]: EV and EV Override plug-ins rewritten for the Nova engine, to play with their TCs.
//! - [`movie`]: Mac QuickTime movies whose movie is in the resource fork, flattened.
//!
//! StuffIt, Compact Pro and the like need a real decompressor; [`unpack::External`] lets the caller
//! supply one (the batch converter runs The Unarchiver's `unar`).

pub mod applefile;
pub mod binhex;
pub mod crc;
pub mod evn;
pub mod fork;
pub mod graphics;
pub mod macbinary;
pub mod macroman;
pub mod movie;
pub mod nova;
pub mod plugin;
pub mod port;
mod quicktime;
pub mod resource;
pub mod rez;
pub mod sniff;
pub mod unpack;

pub use resource::{MacFile, OsType, Resource, ResourceFile};

use std::fmt;

#[derive(Debug)]
pub enum Error {
    /// The bytes aren't laid out as the format says.
    Format(String),
    Io(std::io::Error),
    Zip(String),
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Error::Format(m) => f.write_str(m),
            Error::Io(e) => write!(f, "{e}"),
            Error::Zip(m) => write!(f, "zip: {m}"),
        }
    }
}

impl std::error::Error for Error {}

impl From<std::io::Error> for Error {
    fn from(e: std::io::Error) -> Self {
        Error::Io(e)
    }
}

impl From<zip::result::ZipError> for Error {
    fn from(e: zip::result::ZipError) -> Self {
        Error::Zip(e.to_string())
    }
}

pub type Result<T> = std::result::Result<T, Error>;

pub(crate) fn bad<T>(msg: impl Into<String>) -> Result<T> {
    Err(Error::Format(msg.into()))
}

/// Bounds-checked reads. Every format here is read from untrusted bytes.
pub(crate) mod bytes {
    use crate::{Error, Result};

    pub fn slice(d: &[u8], off: usize, len: usize) -> Result<&[u8]> {
        off.checked_add(len)
            .filter(|&end| end <= d.len())
            .map(|end| &d[off..end])
            .ok_or_else(|| {
                Error::Format(format!(
                    "truncated: {len} bytes wanted at offset {off} of {}",
                    d.len()
                ))
            })
    }

    pub fn u8_at(d: &[u8], off: usize) -> Result<u8> {
        Ok(slice(d, off, 1)?[0])
    }

    pub fn be16(d: &[u8], off: usize) -> Result<u16> {
        Ok(u16::from_be_bytes(slice(d, off, 2)?.try_into().unwrap()))
    }

    pub fn be32(d: &[u8], off: usize) -> Result<u32> {
        Ok(u32::from_be_bytes(slice(d, off, 4)?.try_into().unwrap()))
    }

    pub fn le32(d: &[u8], off: usize) -> Result<u32> {
        Ok(u32::from_le_bytes(slice(d, off, 4)?.try_into().unwrap()))
    }

    pub fn four(d: &[u8], off: usize) -> Result<[u8; 4]> {
        Ok(slice(d, off, 4)?.try_into().unwrap())
    }
}

/// SHA-256 of some bytes, as lower-case hex.
pub fn sha256_hex(data: &[u8]) -> String {
    use sha2::{Digest, Sha256};
    let digest = Sha256::digest(data);
    let mut s = String::with_capacity(64);
    for b in digest {
        s.push_str(&format!("{b:02x}"));
    }
    s
}
