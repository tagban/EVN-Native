//! EVN-Native's plug-in files (docs/plugin-format.md section 6): a zip, under the extension of the
//! game it's for (`.evn` for EV Nova), holding the plug-in's `.rez` files, its movies, music and
//! documents, and `plugin.json` at the top.
//!
//! [`write`] is deterministic: entries in the order given, fixed timestamps, so converting the same
//! plug-in again gives the same bytes and the same SHA-256.

use crate::Result;
use serde::{Deserialize, Serialize};
use std::io::{Cursor, Read, Write};
use zip::write::SimpleFileOptions;
use zip::{CompressionMethod, DateTime};

pub const FORMAT: u32 = 1;
pub const PLUGIN_JSON: &str = "plugin.json";

#[derive(Serialize, Deserialize, Clone, Debug, Default, PartialEq)]
pub struct PluginJson {
    pub format: u32,
    pub name: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub version: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub author: Option<String>,
    /// The exact name of the game it needs. The launcher goes by this, not the extension.
    pub game: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub game_min_version: Option<String>,
    pub category: String,
    /// A total conversion: it brings its own `Nova Files`.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub tc: bool,
    /// The files the game loads, in the order they should load.
    pub files: Vec<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub source: Option<Source>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub converted: Option<Converted>,
}

#[derive(Serialize, Deserialize, Clone, Debug, Default, PartialEq)]
pub struct Source {
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub ambrosia_id: Option<u32>,
    pub file: String,
    pub sha256: String,
}

#[derive(Serialize, Deserialize, Clone, Debug, Default, PartialEq)]
pub struct Converted {
    /// `rez` (repacked only), `mac-resource-fork`, `ev` or `evo`.
    pub from: String,
    pub by: String,
    /// `converted`, `ported`, `tested` or `missing`.
    pub status: String,
    /// The wrappers the original came in, outermost first (`binhex`, `stuffit`, `zip`...).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub via: Vec<String>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Entry {
    pub path: String,
    pub data: Vec<u8>,
}

/// Already compressed: stored, not deflated again.
fn stored(path: &str) -> bool {
    let lower = path.to_ascii_lowercase();
    [
        ".mov", ".mp3", ".mp4", ".jpg", ".jpeg", ".png", ".gif", ".zip", ".sit", ".sitx", ".gz",
        ".pdf",
    ]
    .iter()
    .any(|e| lower.ends_with(e))
}

pub fn write(plugin: &PluginJson, entries: &[Entry]) -> Result<Vec<u8>> {
    let mut w = zip::ZipWriter::new(Cursor::new(Vec::new()));
    let opts = |method| {
        SimpleFileOptions::default()
            .compression_method(method)
            .last_modified_time(DateTime::default())
            .unix_permissions(0o644)
    };
    let mut json =
        serde_json::to_vec_pretty(plugin).map_err(|e| crate::Error::Format(e.to_string()))?;
    json.push(b'\n');
    w.start_file(PLUGIN_JSON, opts(CompressionMethod::Deflated))?;
    w.write_all(&json)?;
    for e in entries {
        let method = if stored(&e.path) {
            CompressionMethod::Stored
        } else {
            CompressionMethod::Deflated
        };
        w.start_file(e.path.as_str(), opts(method))?;
        w.write_all(&e.data)?;
    }
    Ok(w.finish()?.into_inner())
}

/// An `.evn` file's `plugin.json` and its other entries.
pub fn read(d: &[u8]) -> Result<(PluginJson, Vec<Entry>)> {
    let mut z = zip::ZipArchive::new(Cursor::new(d))?;
    let mut plugin = None;
    let mut entries = Vec::new();
    for i in 0..z.len() {
        let mut e = z.by_index(i)?;
        if e.is_dir() {
            continue;
        }
        let path = e.name().to_string();
        let mut data = Vec::with_capacity(e.size() as usize);
        e.read_to_end(&mut data)?;
        if path == PLUGIN_JSON {
            plugin = Some(
                serde_json::from_slice(&data)
                    .map_err(|e| crate::Error::Format(format!("plugin.json: {e}")))?,
            );
        } else {
            entries.push(Entry { path, data });
        }
    }
    match plugin {
        Some(p) => Ok((p, entries)),
        None => crate::bad("no plugin.json"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trip_and_deterministic() {
        let p = PluginJson {
            format: FORMAT,
            name: "Example".into(),
            game: "EV Nova".into(),
            category: "Plugins".into(),
            files: vec!["Example Ships.rez".into(), "Example.mov".into()],
            source: Some(Source {
                ambrosia_id: Some(1234),
                file: "1234_Example.sit.hqx".into(),
                sha256: "00".into(),
            }),
            converted: Some(Converted {
                from: "mac-resource-fork".into(),
                by: "test".into(),
                status: "converted".into(),
                via: vec!["binhex".into()],
            }),
            ..Default::default()
        };
        let entries = vec![
            Entry {
                path: "Example Ships.rez".into(),
                data: b"BRGR....".to_vec(),
            },
            Entry {
                path: "Example.mov".into(),
                data: vec![1, 2, 3],
            },
            Entry {
                path: "Docs/Read Me ï.txt".into(),
                data: b"read me".to_vec(),
            },
        ];
        let a = write(&p, &entries).unwrap();
        let b = write(&p, &entries).unwrap();
        assert_eq!(a, b);
        let (p2, e2) = read(&a).unwrap();
        assert_eq!(p2, p);
        assert_eq!(e2, entries);
    }
}
