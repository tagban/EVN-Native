//! `porting.json`, beside `index.json`: how far each game's add-ons have got, for the tracker on
//! evedit.net (docs/plugin-format.md section 6). It's counted from `index.json`, so it can be made
//! again for any run's output (`evn-convert --porting <output>`).

use serde_json::{Map, Value, json};
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

/// The games, in the tracker's order: (name, extension of ours, whose add-ons they are). Each
/// item counts under its own game (`game` in `index.json`).
const GAMES: [(&str, &str, &str); 3] = [
    ("EV Nova", "evn", "Ambrosia's EV Nova add-ons"),
    ("Escape Velocity", "ev", "Ambrosia's EV add-ons"),
    ("EV Override", "evo", "Ambrosia's EV Override add-ons"),
];

/// The tracker's counts: `converted.status`'s values, then failed (we couldn't make it), skipped
/// (not a plug-in: a utility or guide kept as it is, pictures, a pilot) and todo (not reached).
const COUNTS: [&str; 7] = [
    "converted",
    "ported",
    "tested",
    "missing",
    "failed",
    "skipped",
    "todo",
];

/// Which count an item's status goes in.
fn count_of(status: &str) -> &'static str {
    match status {
        "converted" => "converted",
        "ported" => "ported",
        "tested" => "tested",
        "missing" => "missing",
        "unsupported" | "error" => "failed",
        "asis" | "page" | "not-a-plugin" => "skipped",
        // needs-port (no TC files given), needs-unar (no unar), and anything new.
        _ => "todo",
    }
}

/// `porting.json` for an `index.json`.
pub fn build(index: &Value, updated: &str) -> Value {
    let empty = Vec::new();
    let items = index["items"].as_array().unwrap_or(&empty);
    let mut archives = Vec::new();
    let mut failed = Vec::new();
    for (game, target, from) in GAMES {
        let mine: Vec<&Value> = items.iter().filter(|i| i["game"] == game).collect();
        if mine.is_empty() {
            continue;
        }
        let mut n = [0usize; COUNTS.len()];
        for item in &mine {
            let c = count_of(item["status"].as_str().unwrap_or(""));
            n[COUNTS
                .iter()
                .position(|&x| x == c)
                .unwrap_or(COUNTS.len() - 1)] += 1;
            if c == "failed" {
                failed.push(json!({
                    "game": game,
                    "target": target,
                    "file": item["source"]["file"],
                    "why": why(item),
                }));
            }
        }
        let mut a = Map::new();
        a.insert("game".into(), game.into());
        a.insert("target".into(), target.into());
        a.insert("from".into(), from.into());
        a.insert("files".into(), mine.len().into());
        for (k, v) in COUNTS.iter().zip(n) {
            a.insert((*k).into(), v.into());
        }
        archives.push(Value::Object(a));
    }
    json!({ "format": 1, "updated": updated, "archives": archives, "failed": failed })
}

/// Why an item failed, in one line for people: the first archive that didn't open, or the
/// converter's last note.
fn why(item: &Value) -> String {
    if item["status"] == "error" {
        let note = item["notes"]
            .as_array()
            .and_then(|n| n.last())
            .and_then(|n| n.as_str())
            .unwrap_or("");
        return one_line(&format!("The converter failed on it: {note}"));
    }
    let u = &item["unopened"][0];
    let text = u["why"].as_str().unwrap_or("");
    let what = match u["kind"].as_str().unwrap_or("") {
        "stuffitx" => "A StuffIt X archive",
        "stuffit5" => "A StuffIt 5 archive",
        "stuffit" => "A StuffIt archive",
        "zip" => "A zip",
        "disk image" => "A disk image",
        _ => "An archive",
    };
    let has = |s: &str| text.contains(s);
    if has("assword") {
        "The archive is password-protected.".into()
    } else if has("segment of a split StuffIt") {
        "One part of a split StuffIt archive; the parts have to be joined.".into()
    } else if has("first part of a split zip") {
        "The first part of a split zip; its other parts have to be joined to it.".into()
    } else if has("perhaps part of a split zip") {
        "A zip that's cut short, or one part of a split zip.".into()
    } else if has("Invalid local file header") {
        "A damaged zip.".into()
    } else if has("Couldn't recognize the archive format") {
        format!("{what} the unpacker doesn't recognize.")
    } else if has("no files came out") {
        format!("{what} with nothing the unpacker could read.")
    } else if has("not fully supported") {
        format!("{what} the unpacker can't fully read yet.")
    } else if has("more data than was available") {
        format!("{what} that ends early (cut short).")
    } else if has("Wrong checksum") {
        format!("{what} that fails its checksum when unpacked.")
    } else if has("decrunching") {
        format!("{what} the unpacker can't decompress.")
    } else if text.is_empty() {
        "It didn't open.".into()
    } else {
        one_line(text)
    }
}

/// The first line, at most 160 characters.
fn one_line(s: &str) -> String {
    let line = s.lines().next().unwrap_or("");
    if line.chars().count() <= 160 {
        return line.to_string();
    }
    let cut: String = line.chars().take(159).collect();
    format!("{}…", cut.trim_end())
}

/// A time as `porting.json` gives it: UTC, to the second, such as `2026-12-01T20:30:00Z`.
fn utc(secs: u64) -> String {
    // Days to a civil date (Howard Hinnant's `civil_from_days`).
    let z = (secs / 86400) as i64 + 719_468;
    let (era, doe) = (z.div_euclid(146_097), z.rem_euclid(146_097));
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + (m <= 2) as i64;
    let s = secs % 86400;
    format!(
        "{y:04}-{m:02}-{d:02}T{:02}:{:02}:{:02}Z",
        s / 3600,
        s / 60 % 60,
        s % 60
    )
}

/// Writes `porting.json` beside `index.json` in `dir`, dated now.
pub fn write(dir: &Path, index: &Value) -> std::io::Result<PathBuf> {
    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let path = dir.join("porting.json");
    let json = serde_json::to_string_pretty(&build(index, &utc(now))).unwrap_or_default() + "\n";
    std::fs::write(&path, json)?;
    Ok(path)
}

/// Makes `porting.json` again from the `index.json` in `dir`.
pub fn rewrite(dir: &Path) -> Result<PathBuf, String> {
    let at = dir.join("index.json");
    let text = std::fs::read_to_string(&at).map_err(|e| format!("{}: {e}", at.display()))?;
    let index: Value = serde_json::from_str(&text).map_err(|e| format!("{}: {e}", at.display()))?;
    write(dir, &index).map_err(|e| format!("{}: {e}", dir.display()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dates() {
        assert_eq!(utc(0), "1970-01-01T00:00:00Z");
        assert_eq!(utc(951_782_400), "2000-02-29T00:00:00Z");
        assert_eq!(utc(1_796_157_000), "2026-12-01T20:30:00Z");
    }

    #[test]
    fn counts_add_up() {
        let index = json!({ "items": [
            { "game": "EV Nova", "status": "converted", "source": { "file": "1_A.sit" } },
            { "game": "EV Nova", "status": "page", "source": { "file": "2_B.sit" } },
            { "game": "EV Nova", "status": "unsupported", "source": { "file": "3_C.sitx" },
              "unopened": [{ "kind": "stuffitx", "why": "unar couldn't open it: Archive parsing failed! (Attempted to read more data than was available.); unar exited with status 1" }] },
            { "game": "Escape Velocity", "status": "ported", "source": { "file": "4_D.sit" } },
            { "game": "Escape Velocity", "status": "needs-port", "source": { "file": "5_E.sit" } },
            { "game": "Escape Velocity", "status": "missing", "source": { "file": "6_F.sit" } },
        ]});
        let p = build(&index, "2026-12-01T20:30:00Z");
        let a = p["archives"].as_array().unwrap();
        assert_eq!(a.len(), 2);
        assert_eq!(
            (
                &a[0]["files"],
                &a[0]["converted"],
                &a[0]["skipped"],
                &a[0]["failed"]
            ),
            (&json!(3), &json!(1), &json!(1), &json!(1))
        );
        assert_eq!(
            (
                &a[1]["target"],
                &a[1]["ported"],
                &a[1]["todo"],
                &a[1]["missing"]
            ),
            (&json!("ev"), &json!(1), &json!(1), &json!(1))
        );
        for x in a {
            let sum: u64 = COUNTS.iter().map(|k| x[*k].as_u64().unwrap()).sum();
            assert_eq!(Some(sum), x["files"].as_u64());
        }
        assert_eq!(
            p["failed"][0]["why"],
            "A StuffIt X archive that ends early (cut short)."
        );
        assert_eq!(p["failed"][0]["file"], "3_C.sitx");
    }
}
