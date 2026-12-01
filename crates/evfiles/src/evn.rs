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

/// A plain zip of files as they are: each stored (not compressed), so its bytes are the file's, and
/// dated by its modification time in UTC (two-second steps; before 1980 counts as 1980), in the
/// order given. How a download that was a folder is offered as one file. Writing the same files
/// with the same times again gives the same bytes.
pub fn write_stored_zip(files: &[(String, Vec<u8>, std::time::SystemTime)]) -> Result<Vec<u8>> {
    let mut w = zip::ZipWriter::new(Cursor::new(Vec::new()));
    for (path, data, modified) in files {
        let opts = SimpleFileOptions::default()
            .compression_method(CompressionMethod::Stored)
            .last_modified_time(dos_time(*modified))
            .unix_permissions(0o644);
        w.start_file(path.as_str(), opts)?;
        w.write_all(data)?;
    }
    Ok(w.finish()?.into_inner())
}

/// A time as a zip entry's date, in UTC.
fn dos_time(t: std::time::SystemTime) -> DateTime {
    let secs = match t.duration_since(std::time::UNIX_EPOCH) {
        Ok(d) => d.as_secs() as i64,
        Err(_) => 0,
    };
    let (days, rem) = (secs.div_euclid(86_400), secs.rem_euclid(86_400));
    // Days since 1970-01-01 to a civil date (Howard Hinnant's algorithm).
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = (doy - (153 * mp + 2) / 5 + 1) as u8;
    let month = if mp < 10 { mp + 3 } else { mp - 9 } as u8;
    let year = yoe + era * 400 + i64::from(month <= 2);
    let (h, m, s) = ((rem / 3600) as u8, (rem / 60 % 60) as u8, (rem % 60) as u8);
    if year < 1980 {
        return DateTime::default(); // 1980-01-01 00:00:00
    }
    let year = year.min(2107) as u16;
    DateTime::from_date_and_time(year, month, day, h, m, s).unwrap_or_default()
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
    fn stored_zips_keep_bytes_and_dates() {
        let at = |s: u64| std::time::UNIX_EPOCH + std::time::Duration::from_secs(s);
        let date = |dt: DateTime| {
            (
                dt.year(),
                dt.month(),
                dt.day(),
                dt.hour(),
                dt.minute(),
                dt.second(),
            )
        };
        assert_eq!(date(dos_time(at(1_161_205_653))), (2006, 10, 18, 21, 7, 32));
        assert_eq!(date(dos_time(at(951_868_799))), (2000, 2, 29, 23, 59, 58));
        assert_eq!(date(dos_time(at(315_446_400))), (1980, 1, 1, 0, 0, 0));
        assert_eq!(date(dos_time(at(1_704_067_201))), (2024, 1, 1, 0, 0, 0));
        let files = vec![
            (
                "Read Me.rtf".to_string(),
                b"{\\rtf1}".to_vec(),
                at(1_161_205_653),
            ),
            (
                "Shots/Dësc.png".to_string(),
                vec![0x89, b'P', 1, 2],
                at(951_868_799),
            ),
        ];
        let z = write_stored_zip(&files).unwrap();
        assert_eq!(write_stored_zip(&files).unwrap(), z);
        let mut back = zip::ZipArchive::new(Cursor::new(&z)).unwrap();
        for (i, (path, data, _)) in files.iter().enumerate() {
            let mut e = back.by_index(i).unwrap();
            assert_eq!(e.name(), path);
            assert_eq!(e.compression(), CompressionMethod::Stored);
            let mut got = Vec::new();
            e.read_to_end(&mut got).unwrap();
            assert_eq!(&got, data);
        }
    }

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
