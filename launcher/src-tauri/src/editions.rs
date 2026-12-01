//! The player's folders (docs/PLAN.md, *Plug-ins and TCs*): `EV Nova` in the home folder, a folder per
//! edition with its Plugins/, Pilots/ and edition.json (the plug-ins chosen, by name). The game's shell
//! (runtime/portable/shell.c) reads the same files: EVN_EDITION names the edition, and a TC's own files
//! sit in its edition's folder as downloaded (a zip, read in place).

use serde::Serialize;
use std::fs;
use std::path::{Path, PathBuf};

/// The editions the launcher offers by name, and the TC each needs (mirror.json's id).
pub const KNOWN: &[(&str, Option<&str>, &str)] = &[
    ("EV Nova", None, "Matt Burch and ATMOS, 2002"),
    ("EV Override", Some("ev-override-for-nova"), "Peter Cartwright and Matt Burch, 2000, on the Nova engine"),
    ("EV Classic", Some("ev-classic-for-nova"), "Matt Burch, 1996, on the Nova engine"),
];

/// The player's EV Nova folder: EVN_HOME when set (tests; the game's shell reads it too), else
/// ~/EV Nova.
pub fn home() -> PathBuf {
    if let Some(h) = std::env::var_os("EVN_HOME").filter(|h| !h.is_empty() && h != "0") {
        return PathBuf::from(h);
    }
    // the user's folder: HOME, or on Windows USERPROFILE (C:\Users\<name>)
    let h = ["HOME", "USERPROFILE"].iter().find_map(|k| std::env::var_os(k).filter(|v| !v.is_empty()))
        .map(PathBuf::from).unwrap_or_else(|| PathBuf::from("."));
    h.join("EV Nova")
}

pub fn edition_dir(name: &str) -> PathBuf {
    home().join(name)
}

#[derive(Serialize, Clone)]
pub struct Edition {
    pub name: String,
    pub about: String,
    /// its TC is here (always, for EV Nova itself)
    pub installed: bool,
    /// mirror.json's id, to download it
    pub tc: Option<String>,
    pub size: u64,
}

fn is_tc_entry(p: &Path) -> bool {
    let name = p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    if name.starts_with('.') || ["Plugins", "Pilots", "edition.json"].contains(&name.as_str()) {
        return false;
    }
    if p.is_dir() {
        return true;
    }
    let lower = name.to_lowercase();
    lower.ends_with(".zip") || lower.ends_with(".nplay")
}

/// The TC is in the edition's folder: anything there besides its Plugins, Pilots and edition.json.
pub fn tc_installed(name: &str) -> bool {
    fs::read_dir(edition_dir(name)).into_iter().flatten().flatten().any(|e| is_tc_entry(&e.path()))
}

/// The editions: the known three, then any other folder in EV Nova that holds a TC.
pub fn list(mirror: &[crate::fetch::MirrorFile]) -> Vec<Edition> {
    let mut out: Vec<Edition> = KNOWN
        .iter()
        .map(|(name, tc, about)| Edition {
            name: name.to_string(),
            about: about.to_string(),
            installed: tc.is_none() || tc_installed(name),
            tc: tc.map(str::to_string),
            size: tc.and_then(|id| mirror.iter().find(|f| f.id == id)).map(|f| f.size).unwrap_or(0),
        })
        .collect();
    let mut others: Vec<String> = fs::read_dir(home())
        .into_iter()
        .flatten()
        .flatten()
        .filter(|e| e.path().is_dir())
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| !n.starts_with('.') && !KNOWN.iter().any(|k| k.0 == n) && tc_installed(n))
        .collect();
    others.sort();
    for n in others {
        out.push(Edition { name: n, about: "a total conversion".into(), installed: true, tc: None, size: 0 });
    }
    out
}

#[derive(Serialize, Clone)]
pub struct Plugin {
    pub name: String,
    pub on: bool,
}

fn is_plugin(p: &Path) -> bool {
    let name = p.file_name().map(|n| n.to_string_lossy().to_lowercase()).unwrap_or_default();
    if name.starts_with('.') {
        return false;
    }
    p.is_dir() || [".rez", ".zip", ".evn", ".evo", ".ev"].iter().any(|x| name.ends_with(x))
}

fn chosen(ed: &str) -> Vec<String> {
    let t = fs::read_to_string(edition_dir(ed).join("edition.json")).unwrap_or_default();
    let v: serde_json::Value = serde_json::from_str(&t).unwrap_or_default();
    v["plugins"].as_array().into_iter().flatten().filter_map(|s| s.as_str().map(str::to_string)).collect()
}

/// The edition's plug-ins (its Plugins folder), in name order, each chosen or not.
pub fn plugins(ed: &str) -> Vec<Plugin> {
    let on = chosen(ed);
    let mut names: Vec<String> = fs::read_dir(edition_dir(ed).join("Plugins"))
        .into_iter()
        .flatten()
        .flatten()
        .filter(|e| is_plugin(&e.path()))
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .collect();
    names.sort_by_key(|n| n.to_lowercase());
    names.into_iter().map(|n| Plugin { on: on.contains(&n), name: n }).collect()
}

/// Chooses a plug-in or not: edition.json keeps the others it lists (a TC's own plug-ins, chosen in the
/// game), in their order.
pub fn set_plugin(ed: &str, name: &str, on: bool) -> Result<(), String> {
    let dir = edition_dir(ed);
    fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    let path = dir.join("edition.json");
    let mut v: serde_json::Value = serde_json::from_str(&fs::read_to_string(&path).unwrap_or_default()).unwrap_or_else(|_| serde_json::json!({}));
    if !v.is_object() {
        v = serde_json::json!({});
    }
    let mut list: Vec<String> = v["plugins"].as_array().into_iter().flatten().filter_map(|s| s.as_str().map(str::to_string)).collect();
    list.retain(|n| n != name);
    if on {
        list.push(name.to_string());
        list.sort_by_key(|n| n.to_lowercase()); // the game loads them in name order, as CE does
    }
    v["plugins"] = serde_json::json!(list);
    fs::write(&path, serde_json::to_string_pretty(&v).unwrap() + "\n").map_err(|e| e.to_string())
}

fn copy_missing(src: &Path, dst: &Path) -> usize {
    let mut n = 0;
    if src.is_dir() {
        let _ = fs::create_dir_all(dst);
        for e in fs::read_dir(src).into_iter().flatten().flatten() {
            let name = e.file_name();
            if name.to_string_lossy().starts_with('.') {
                continue;
            }
            n += copy_missing(&e.path(), &dst.join(&name));
        }
    } else if !dst.exists() && fs::copy(src, dst).is_ok() {
        n += 1;
    }
    n
}

/// A folder of the player's own: its plug-ins and pilots copied into EV Nova's (never moved), each
/// only when there's nothing of that name yet. The number of files copied.
pub fn copy_own(game: &Path) -> usize {
    let ed = edition_dir("EV Nova");
    let mut n = 0;
    for (from, to) in [("Nova Plug-ins", "Plugins"), ("Plug-ins", "Plugins"), ("Pilots", "Pilots"), ("Nova Pilots", "Pilots")] {
        let src = game.join(from);
        if src.is_dir() {
            for e in fs::read_dir(&src).into_iter().flatten().flatten() {
                let name = e.file_name();
                if !name.to_string_lossy().starts_with('.') {
                    n += copy_missing(&e.path(), &ed.join(to).join(&name));
                }
            }
        }
    }
    n
}

/// How the game shows (the launcher's Display choices), in the player's folder's settings.json: the
/// game's shell reads it at the start and keeps its own settings in the same file, so the rest of
/// the file is kept as it is.
#[derive(Serialize, Clone)]
pub struct Display {
    /// in a window (else full screen); Cmd+F in the game switches, and the game remembers it here
    pub window: bool,
    /// the screen's pixels to one of the game's: 0 is the screen's own (2 on a Retina screen, so the
    /// game is the size everything else is), 1 gives it every pixel
    pub zoom: u32,
}

fn settings_path() -> PathBuf {
    home().join("settings.json")
}

fn read_settings() -> serde_json::Value {
    let v: serde_json::Value = serde_json::from_str(&fs::read_to_string(settings_path()).unwrap_or_default()).unwrap_or_default();
    if v.is_object() { v } else { serde_json::json!({}) }
}

pub fn display() -> Display {
    let v = read_settings();
    Display { window: v["window"].as_bool().unwrap_or(false), zoom: v["zoom"].as_f64().map(|z| z.round() as u32).unwrap_or(0) }
}

pub fn set_display(d: &Display) -> Result<(), String> {
    let mut v = read_settings();
    v["window"] = serde_json::json!(d.window);
    v["zoom"] = serde_json::json!(d.zoom.min(8));
    fs::create_dir_all(home()).map_err(|e| e.to_string())?;
    fs::write(settings_path(), serde_json::to_string_pretty(&v).unwrap() + "\n").map_err(|e| e.to_string())
}
