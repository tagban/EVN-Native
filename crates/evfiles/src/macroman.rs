//! Mac Roman, the text encoding of resource types, resource names and Mac file names.
//!
//! The low half is ASCII. The high half follows Apple's current table (0xDB is the euro sign; before
//! Mac OS 8.5 it was the currency sign).

const HIGH: [u16; 128] = [
    0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, // 80
    0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9, 0x00E8, // 88
    0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, // 90
    0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC, // 98
    0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF, // A0
    0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8, // A8
    0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, // B0
    0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8, // B8
    0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, // C0
    0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153, // C8
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, // D0
    0x00FF, 0x0178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02, // D8
    0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, // E0
    0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4, // E8
    0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC, // F0
    0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7, // F8
];

pub fn decode_byte(b: u8) -> char {
    if b < 0x80 {
        b as char
    } else {
        char::from_u32(HIGH[(b - 0x80) as usize] as u32).unwrap()
    }
}

/// Mac Roman bytes to text. Every byte has a character, so this never fails.
pub fn decode(b: &[u8]) -> String {
    b.iter().map(|&c| decode_byte(c)).collect()
}

pub fn encode_char(c: char) -> Option<u8> {
    let u = c as u32;
    if u < 0x80 {
        return Some(u as u8);
    }
    HIGH.iter()
        .position(|&h| h as u32 == u)
        .map(|i| 0x80 + i as u8)
}

/// Text to Mac Roman, or `None` if a character has no Mac Roman byte.
pub fn encode(s: &str) -> Option<Vec<u8>> {
    s.chars().map(encode_char).collect()
}

/// Text to Mac Roman, with `?` for characters it doesn't have.
pub fn encode_lossy(s: &str) -> Vec<u8> {
    s.chars().map(|c| encode_char(c).unwrap_or(b'?')).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn novas_accented_letters() {
        // docs/plugin-format.md section 1.
        for (c, b) in [
            ('ï', 0x95),
            ('ë', 0x91),
            ('ö', 0x9A),
            ('ü', 0x9F),
            ('ÿ', 0xD8),
            ('ä', 0x8A),
            ('ç', 0x8D),
        ] {
            assert_eq!(encode_char(c), Some(b), "{c}");
            assert_eq!(decode_byte(b), c);
        }
        assert_eq!(encode("shïp").unwrap(), b"sh\x95p");
    }

    #[test]
    fn whole_high_half_matches_pythons_mac_roman() {
        // `bytes(range(128, 256)).decode('mac_roman')` in Python 3.
        let python = "ÄÅÇÉÑÖÜáàâäãåçéèêëíìîïñóòôöõúùûü†°¢£§•¶ß®©™´¨≠ÆØ∞±≤≥¥µ∂∑∏π∫ªºΩæø¿¡¬√ƒ≈∆«»…\u{a0}ÀÃÕŒœ–—“”‘’÷◊ÿŸ⁄€‹›ﬁﬂ‡·‚„‰ÂÊÁËÈÍÎÏÌÓÔ\u{f8ff}ÒÚÛÙıˆ˜¯˘˙˚¸˝˛ˇ";
        let ours = decode(&(128..=255u8).collect::<Vec<_>>());
        assert_eq!(ours, python);
        assert_eq!(encode(&ours).unwrap(), (128..=255u8).collect::<Vec<_>>());
    }
}
