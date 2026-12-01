//! What a file is, from its first bytes (and, where formats have no magic number, its name).

use crate::{applefile, binhex, macbinary, rez};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum Kind {
    Zip,
    /// The first part of a zip split across files (`PK 07 08`), or a later part.
    SplitZip,
    Rez,
    AppleSingle,
    AppleDouble,
    BinHex,
    MacBinary,
    Gzip,
    /// StuffIt 1.5 to 4.5 (`SIT!` ... `rLau`).
    StuffIt,
    /// StuffIt 5 (`StuffIt (c)1997-`).
    StuffIt5,
    /// StuffIt X (`.sitx`).
    StuffItX,
    /// One segment of a StuffIt archive split across files (`name.sit.1`, `.2`...).
    StuffItSegment,
    CompactPro,
    Rar,
    SevenZip,
    /// A Mac disk image (`.dmg`, `.img`, `.image`).
    DiskImage,
    Other,
}

impl Kind {
    /// Formats this crate can't open, which The Unarchiver's `unar` can.
    pub fn needs_unar(self) -> bool {
        matches!(
            self,
            Kind::StuffIt
                | Kind::StuffIt5
                | Kind::StuffItX
                | Kind::CompactPro
                | Kind::Rar
                | Kind::SevenZip
                | Kind::DiskImage
        )
    }

    /// Archives of any kind: things that hold other files.
    pub fn is_archive(self) -> bool {
        !matches!(self, Kind::Rez | Kind::Other)
    }

    pub fn label(self) -> &'static str {
        match self {
            Kind::Zip => "zip",
            Kind::SplitZip => "split zip",
            Kind::Rez => "rez",
            Kind::AppleSingle => "applesingle",
            Kind::AppleDouble => "appledouble",
            Kind::BinHex => "binhex",
            Kind::MacBinary => "macbinary",
            Kind::Gzip => "gzip",
            Kind::StuffIt => "stuffit",
            Kind::StuffIt5 => "stuffit5",
            Kind::StuffItX => "stuffitx",
            Kind::StuffItSegment => "stuffit segment",
            Kind::CompactPro => "compactpro",
            Kind::Rar => "rar",
            Kind::SevenZip => "7z",
            Kind::DiskImage => "disk image",
            Kind::Other => "other",
        }
    }
}

const STUFFIT_MAGICS: [&[u8; 4]; 12] = [
    b"SIT!", b"ST46", b"ST50", b"ST60", b"ST65", b"STin", b"STi2", b"STi3", b"STi4", b"STi5",
    b"ST4\x30", b"ST4\x35",
];

fn ext_is(name: &str, exts: &[&str]) -> bool {
    let lower = name.to_ascii_lowercase();
    exts.iter().any(|e| lower.ends_with(e))
}

pub fn sniff(name: &str, d: &[u8]) -> Kind {
    let starts = |m: &[u8]| d.starts_with(m);
    if starts(b"PK\x03\x04") || starts(b"PK\x05\x06") {
        return Kind::Zip;
    }
    if starts(b"PK\x07\x08") || starts(b"PK\x30\x30") {
        return Kind::SplitZip;
    }
    if rez::is_rez(d) {
        return Kind::Rez;
    }
    if applefile::is_apple_single(d) {
        return Kind::AppleSingle;
    }
    if applefile::is_apple_double(d) {
        return Kind::AppleDouble;
    }
    if starts(b"\x1f\x8b") {
        return Kind::Gzip;
    }
    if d.len() >= 14 && STUFFIT_MAGICS.iter().any(|m| d.starts_with(*m)) && &d[10..14] == b"rLau" {
        return Kind::StuffIt;
    }
    if starts(b"StuffIt (c)1997-") {
        return Kind::StuffIt5;
    }
    if starts(b"StuffIt!") || starts(b"StuffIt?") {
        return Kind::StuffItX;
    }
    if starts(b"Rar!\x1a\x07") {
        return Kind::Rar;
    }
    if starts(b"7z\xbc\xaf\x27\x1c") {
        return Kind::SevenZip;
    }
    if binhex::detect(d) {
        return Kind::BinHex;
    }
    if macbinary::detect(d) {
        return Kind::MacBinary;
    }
    // Compact Pro: 01 01, then the offset of its directory, which must fit the file.
    if d.len() > 8 && d[0] == 1 && d[1] == 1 {
        let dir = u32::from_be_bytes(d[4..8].try_into().unwrap()) as usize;
        if dir >= 8 && dir < d.len() {
            return Kind::CompactPro;
        }
    }
    // UDIF disk images end with a 512-byte "koly" trailer.
    if d.len() >= 512 && &d[d.len() - 512..d.len() - 508] == b"koly" {
        return Kind::DiskImage;
    }
    if ext_is(name, &[".dmg", ".img", ".image", ".smi"]) {
        return Kind::DiskImage;
    }
    let lower = name.to_ascii_lowercase();
    if let Some(dot) = lower.rfind('.') {
        let tail = &lower[dot + 1..];
        if !tail.is_empty()
            && tail.chars().all(|c| c.is_ascii_digit())
            && lower[..dot].ends_with(".sit")
        {
            return Kind::StuffItSegment;
        }
    }
    Kind::Other
}
