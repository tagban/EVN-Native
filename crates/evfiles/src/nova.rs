//! Facts about EV Nova's resource types (docs/plugin-types-nova.md).

use crate::resource::{OsType, ResourceFile};

/// Nova's 23 data types and the size of one record (0 for `dësc`, which varies), from
/// docs/plugin-types-nova.md. Each size matches the records in Nova's own files.
pub const DATA_TYPES: [(&str, usize); 23] = [
    ("bööm", 6),
    ("chär", 362),
    ("cölr", 244),
    ("crön", 822),
    ("dësc", 0),
    ("düde", 88),
    ("flët", 306),
    ("gövt", 192),
    ("ïntf", 166),
    ("jünk", 676),
    ("mïsn", 1970),
    ("nëbu", 534),
    ("öops", 282),
    ("oütf", 1028),
    ("përs", 400),
    ("ränk", 152),
    ("röid", 40),
    ("shän", 192),
    ("shïp", 1860),
    ("spïn", 12),
    ("spöb", 1118),
    ("sÿst", 428),
    ("wëap", 134),
];

/// Nova's sprite types.
pub const SPRITE_TYPES: [&str; 2] = ["rlëD", "rlë8"];

/// Classic Mac types the game also reads from plug-ins: its interface, pictures, sounds and text.
pub const INTERFACE_TYPES: [&str; 11] = [
    "PICT", "snd ", "STR#", "STR ", "DITL", "DLOG", "ALRT", "cicn", "ppat", "MENU", "dsïg",
];

/// Whether the resources include types the game reads from plug-ins, of any kind.
pub fn has_plugin_types(rf: &ResourceFile) -> bool {
    has_game_types(rf)
        || rf.resources.iter().any(|r| {
            INTERFACE_TYPES
                .iter()
                .any(|t| OsType::parse(t) == Some(r.kind))
        })
}

/// Whether the resources include code: an application, a system extension, or an add-on for an
/// editor (ResEdit's `RSSC`), not a plug-in. The `?DEF`s draw menus, windows, controls and lists.
pub fn has_code(rf: &ResourceFile) -> bool {
    rf.resources.iter().any(|r| {
        matches!(
            &r.kind.0,
            b"CODE"
                | b"cfrg"
                | b"DRVR"
                | b"INIT"
                | b"cdev"
                | b"LDEF"
                | b"MDEF"
                | b"CDEF"
                | b"WDEF"
                | b"PACK"
                | b"RSSC"
                | b"XCMD"
                | b"XFCN"
        )
    })
}

/// Whether the resources include any of Nova's 23 data types ([`DATA_TYPES`]): game data, rather
/// than an editor's own dialogs, templates or pictures.
pub fn has_data_types(rf: &ResourceFile) -> bool {
    rf.resources.iter().any(|r| record_size(r.kind).is_some())
}

/// Finder types of plug-ins, by game.
pub const NOVA_PLUGIN: &str = "Npïf";
pub const OVERRIDE_PLUGIN: &str = "Opïf";
pub const CLASSIC_PLUGIN: &str = "Mpïf";

fn record_size(kind: OsType) -> Option<usize> {
    DATA_TYPES
        .iter()
        .find(|(t, _)| OsType::parse(t) == Some(kind))
        .map(|&(_, s)| s)
}

/// Whether the resources include any of Nova's data or sprite types: what an EV-family plug-in
/// holds, rather than a readme's styles or an application's code.
pub fn has_game_types(rf: &ResourceFile) -> bool {
    rf.resources.iter().any(|r| {
        record_size(r.kind).is_some()
            || SPRITE_TYPES
                .iter()
                .any(|t| OsType::parse(t) == Some(r.kind))
    })
}

/// Of the records of Nova's fixed-size data types, how many have Nova's size, out of how many.
/// EV and EV Override use some of the same type codes with other layouts, so a file whose records
/// mostly have other sizes isn't in Nova's layout.
pub fn layout_matches(rf: &ResourceFile) -> (usize, usize) {
    let (mut good, mut total) = (0, 0);
    for r in &rf.resources {
        if let Some(size) = record_size(r.kind).filter(|&s| s > 0) {
            total += 1;
            if r.data.len() == size {
                good += 1;
            }
        }
    }
    (good, total)
}

#[cfg(test)]
mod tests {
    #[test]
    fn type_codes_are_mac_roman() {
        for (t, _) in super::DATA_TYPES {
            assert!(crate::OsType::parse(t).is_some(), "{t}");
        }
    }
}
