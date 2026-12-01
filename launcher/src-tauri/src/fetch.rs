//! Downloads: EV Nova Community Edition and the TCs, from the list in mirror.json (docs/PLAN.md, *The
//! launcher*): each file's addresses in the order to try (escape-velocity.games first, then our
//! mirror on files.evedit.net), its size and SHA-256, checked whichever address answers. The launcher
//! ships a copy of the list and refreshes it when it can.

use crate::setup::{hex, Env};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};

const LIST_URLS: &[&str] = &["https://evedit.net/archive/mirror.json", "https://files.evedit.net/mirror/mirror.json"];

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct MirrorFile {
    pub id: String,
    pub name: String,
    pub kind: String,
    pub file: String,
    pub size: u64,
    pub sha256: String,
    pub urls: Vec<String>,
}

/// The list: the newest one fetched (<data>/mirror.json), else the one the launcher shipped with.
pub fn list(app: &dyn Env, shipped: &Path) -> Vec<MirrorFile> {
    let saved = app.data_dir().map(|d| d.join("mirror.json")).ok();
    for p in saved.iter().chain(std::iter::once(&shipped.to_path_buf())) {
        if let Ok(t) = fs::read_to_string(p) {
            if let Ok(v) = serde_json::from_str::<serde_json::Value>(&t) {
                if let Ok(files) = serde_json::from_value::<Vec<MirrorFile>>(v["files"].clone()) {
                    return files;
                }
            }
        }
    }
    Vec::new()
}

/// Fetches the list again (quietly: the saved or shipped one stays when both addresses fail).
pub fn refresh(app: &dyn Env) {
    for url in LIST_URLS {
        let Ok(resp) = ureq::get(url).timeout(std::time::Duration::from_secs(10)).call() else { continue };
        let Ok(text) = resp.into_string() else { continue };
        let ok = serde_json::from_str::<serde_json::Value>(&text).ok().is_some_and(|v| v["format"] == 1 && v["files"].is_array());
        if ok {
            if let Ok(d) = app.data_dir() {
                let _ = fs::create_dir_all(&d);
                let _ = fs::write(d.join("mirror.json"), text);
            }
            return;
        }
    }
}

/// Downloads one file of the list into dest (a file path), trying each address in turn; the bytes are
/// kept only when their size and SHA-256 match.
pub fn download(app: &dyn Env, cancel: &AtomicBool, f: &MirrorFile, dest: &Path, step: &str) -> Result<(), String> {
    if let Some(parent) = dest.parent() {
        fs::create_dir_all(parent).map_err(|e| e.to_string())?;
    }
    let part = dest.with_extension("part");
    let mut last_err = String::from("no address to download it from");
    for url in &f.urls {
        app.log(&format!("> {url}"));
        let resp = match ureq::get(url).call() {
            Ok(r) => r,
            Err(e) => {
                last_err = format!("{url}: {e}");
                app.log(&last_err);
                continue;
            }
        };
        let mut reader = resp.into_reader();
        let mut out = fs::File::create(&part).map_err(|e| format!("{}: {e}", part.display()))?;
        let mut h = Sha256::new();
        let mut got: u64 = 0;
        let mut buf = vec![0u8; 1 << 16];
        let mut shown = std::time::Instant::now();
        let result: Result<(), String> = loop {
            if cancel.load(Ordering::Relaxed) {
                break Err("Canceled.".into());
            }
            let n = match reader.read(&mut buf) {
                Ok(n) => n,
                Err(e) => break Err(format!("{url}: {e}")),
            };
            if n == 0 {
                break Ok(());
            }
            h.update(&buf[..n]);
            if let Err(e) = out.write_all(&buf[..n]) {
                break Err(format!("{}: {e}", part.display()));
            }
            got += n as u64;
            if shown.elapsed().as_millis() >= 100 {
                shown = std::time::Instant::now();
                let frac = if f.size > 0 { got as f64 / f.size as f64 } else { 0.0 };
                app.progress(0.95 * frac, format!("{step} {} of {} MB", got >> 20, f.size >> 20));
            }
        };
        drop(out);
        if let Err(e) = result {
            let _ = fs::remove_file(&part);
            if e == "Canceled." {
                return Err(e);
            }
            last_err = e;
            app.log(&last_err);
            continue;
        }
        let sha = hex(&h.finalize());
        if got != f.size || sha != f.sha256 {
            let _ = fs::remove_file(&part);
            last_err = format!("{url}: not the expected file ({got} bytes, SHA-256 {sha})");
            app.log(&last_err);
            continue;
        }
        fs::rename(&part, dest).map_err(|e| e.to_string())?;
        return Ok(());
    }
    Err(format!("Couldn't download {}: {last_err}", f.name))
}

/// Unpacks a zip into a new folder (replacing it), skipping the Mac's own extras (__MACOSX, ._ files).
pub fn unzip(zipfile: &Path, into: &Path) -> Result<(), String> {
    let f = fs::File::open(zipfile).map_err(|e| format!("{}: {e}", zipfile.display()))?;
    let mut z = zip::ZipArchive::new(f).map_err(|e| format!("{}: {e}", zipfile.display()))?;
    let _ = fs::remove_dir_all(into);
    fs::create_dir_all(into).map_err(|e| e.to_string())?;
    for i in 0..z.len() {
        let mut e = z.by_index(i).map_err(|e| e.to_string())?;
        let Some(rel) = e.enclosed_name() else { continue };
        if rel.components().any(|c| {
            let s = c.as_os_str().to_string_lossy();
            s == "__MACOSX" || s.starts_with("._") || s == ".DS_Store"
        }) {
            continue;
        }
        let to: PathBuf = into.join(rel);
        if e.is_dir() {
            fs::create_dir_all(&to).map_err(|e| e.to_string())?;
            continue;
        }
        if let Some(p) = to.parent() {
            fs::create_dir_all(p).map_err(|e| e.to_string())?;
        }
        let mut out = fs::File::create(&to).map_err(|e| format!("{}: {e}", to.display()))?;
        std::io::copy(&mut e, &mut out).map_err(|e| format!("{}: {e}", to.display()))?;
    }
    Ok(())
}
