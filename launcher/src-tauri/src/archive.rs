//! The Archive: evedit.net's plug-ins, listed and installed (site/design/spec.md, "Where the files
//! live" and "Going live: added.json").
//!
//! - `index.json`, from evedit.net, else files.evedit.net, fetched every 7 to 14 days or when asked;
//!   the last copy that loaded is kept.
//! - then `added.json`, the plug-ins published since the last release (files.evedit.net, else the
//!   service's own copy), fetched each time the Archive opens. Items `index.json` lacks go last, in
//!   the order they were published. When both have an item, the added one wins if its
//!   `submitted.seq` is past `index.json`'s `added_through`.
//! - An added item is published as it was sent, so it may be a `.rez`, `.zip`, `.hqx` or `.bin`:
//!   it's made into an `.evn` on install (convert.rs), as a plug-in a player brings.

use crate::convert;
use crate::editions;
use crate::evedit;
use crate::setup::Env;
use serde_json::{json, Map, Value};
use std::collections::HashMap;
use std::fs;
use std::path::PathBuf;
use std::time::{SystemTime, UNIX_EPOCH};

fn dir(app: &dyn Env) -> Result<PathBuf, String> {
    Ok(app.data_dir()?.join("archive"))
}

fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

fn read_json(p: &std::path::Path) -> Option<Value> {
    serde_json::from_str(&fs::read_to_string(p).ok()?).ok()
}

fn write_json(p: &std::path::Path, v: &Value) -> Result<(), String> {
    fs::create_dir_all(p.parent().unwrap()).map_err(|e| e.to_string())?;
    fs::write(p, serde_json::to_string(v).unwrap()).map_err(|e| e.to_string())
}

fn is_list(v: &Value) -> bool {
    v["format"] == 1 && v["items"].is_array()
}

/// Fetches the first address that answers with a list, keeping it at `keep`.
fn fetch_list(app: &dyn Env, urls: &[String], keep: &std::path::Path) -> Result<String, String> {
    let mut errs = Vec::new();
    for url in urls {
        match evedit::get_text(url) {
            Ok(text) => match serde_json::from_str::<Value>(&text) {
                Ok(v) if is_list(&v) => {
                    write_json(keep, &v)?;
                    return Ok(url.clone());
                }
                _ => errs.push(format!("{url}: not a list")),
            },
            Err(e) => errs.push(e),
        }
    }
    for e in &errs {
        app.log(e);
    }
    Err(errs.join("; "))
}

/// `index.json`: refreshed when asked or when it's 7 to 14 days old (the day picked when it was
/// fetched, so launchers don't all ask at once).
fn index(app: &dyn Env, refresh: bool, notes: &mut Vec<String>) -> Result<Value, String> {
    let d = dir(app)?;
    let keep = d.join("index.json");
    let state_path = d.join("state.json");
    let mut state = read_json(&state_path).unwrap_or_else(|| json!({}));
    let due = state["index_next"].as_u64().unwrap_or(0) <= now();
    if refresh || due || !keep.exists() {
        let urls = [format!("{}/archive/index.json", evedit::site_base(app)), format!("{}/archive/index.json", evedit::files_base(app))];
        match fetch_list(app, &urls, &keep) {
            Ok(_) => {
                let mut r = [0u8; 1];
                let _ = getrandom::getrandom(&mut r);
                state["index_at"] = json!(now());
                state["index_next"] = json!(now() + 86400 * (7 + (r[0] as u64 % 8)));
                let _ = write_json(&state_path, &state);
            }
            Err(_) if keep.exists() => notes.push("The archive's list couldn't be fetched; this is the copy from before.".into()),
            Err(_) => notes.push("The archive's list couldn't be fetched.".into()),
        }
    }
    Ok(read_json(&keep).filter(is_list).unwrap_or_else(|| json!({ "format": 1, "items": [] })))
}

/// `added.json`: the plug-ins published since the last release.
fn added(app: &dyn Env, notes: &mut Vec<String>) -> Result<Value, String> {
    let keep = dir(app)?.join("added.json");
    let urls = [format!("{}/archive/added.json", evedit::files_base(app)), format!("{}/v1/added.json", evedit::api_base(app))];
    if fetch_list(app, &urls, &keep).is_err() {
        notes.push("The newest plug-ins couldn't be fetched.".into());
    }
    Ok(read_json(&keep).filter(is_list).unwrap_or_else(|| json!({ "format": 1, "items": [] })))
}

/// The two lists as one: `index.json`'s items, then those only `added.json` has, in the order
/// they were published; an added item replaces the release's when it's newer.
pub fn merge(index: &Value, added: &Value) -> Vec<Value> {
    let through = index["added_through"].as_u64().unwrap_or(0);
    let mut items: Vec<Value> = index["items"].as_array().cloned().unwrap_or_default();
    let mut at: HashMap<String, usize> = HashMap::new();
    for (i, it) in items.iter().enumerate() {
        if let Some(id) = it["id"].as_str() {
            at.insert(id.to_string(), i);
        }
    }
    let mut extra: Vec<Value> = added["items"].as_array().cloned().unwrap_or_default();
    extra.sort_by_key(|it| it["submitted"]["seq"].as_u64().unwrap_or(0));
    for mut it in extra {
        let Some(id) = it["id"].as_str().map(str::to_string) else { continue };
        it["added"] = json!(true);
        match at.get(&id) {
            Some(&i) => {
                if it["submitted"]["seq"].as_u64().unwrap_or(0) > through {
                    items[i] = it;
                }
            }
            None => {
                at.insert(id, items.len());
                items.push(it);
            }
        }
    }
    items
}

fn installed_path(app: &dyn Env) -> Result<PathBuf, String> {
    Ok(dir(app)?.join("installed.json"))
}

fn installed(app: &dyn Env) -> Map<String, Value> {
    installed_path(app).ok().and_then(|p| read_json(&p)).and_then(|v| v.as_object().cloned()).unwrap_or_default()
}

/// The archive's items the launcher can install (those with a file of ours, or a file as sent),
/// with what's installed here.
/// The archive's installable items, each with the edition it goes into (its game's, which is the
/// current edition's for a plug-in made for it).
pub fn list(app: &dyn Env, refresh: bool, current: &str) -> Result<Value, String> {
    let mut notes = Vec::new();
    let idx = index(app, refresh, &mut notes)?;
    let add = added(app, &mut notes)?;
    let mut items = merge(&idx, &add);
    write_json(&dir(app)?.join("merged.json"), &json!({ "items": items }))?;
    let inst = installed(app);
    items.retain(|it| it["path"].is_string() && it["file"].is_string());
    let out: Vec<Value> = items
        .into_iter()
        .map(|it| {
            let id = it["id"].as_str().unwrap_or("");
            let here = inst.get(id);
            json!({
                "id": id, "name": it["name"], "category": it["category"], "game": it["game"], "status": it["status"],
                "description": it["description"], "author": it["author"], "version": it["version"],
                "file": it["file"], "size": it["size"], "added": it["added"].as_bool().unwrap_or(false),
                "submitted": it["submitted"], "resources": it["resources"], "changes": it["changes"],
                "installed": here.map(|h| json!({ "edition": h["edition"], "file": h["file"], "current": h["sha256"] == it["sha256"] })),
                "edition": evedit::edition_for(it["game"].as_str().unwrap_or(""), current),
            })
        })
        .collect();
    Ok(json!({ "items": out, "notes": notes, "current": current, "index_at": read_json(&dir(app)?.join("state.json")).map(|s| s["index_at"].clone()) }))
}

fn safe_name(name: &str) -> String {
    let s: String = name.chars().map(|c| if c.is_control() || "/\\:*?\"<>|".contains(c) { '_' } else { c }).collect();
    let s = s.trim().trim_end_matches('.').to_string();
    if s.is_empty() {
        "Plug-in".into()
    } else {
        s
    }
}

/// Downloads an item into its edition's Plugins folder and chooses it. A file that isn't ours
/// already is made into an `.evn` first.
pub fn install(app: &dyn Env, id: &str, current: &str) -> Result<Value, String> {
    let merged = read_json(&dir(app)?.join("merged.json")).ok_or("Open the Archive first.")?;
    let it = merged["items"].as_array().into_iter().flatten().find(|i| i["id"] == id).cloned().ok_or("That isn't in the archive.")?;
    let path = it["path"].as_str().ok_or("That item has no file to install.")?;
    let file = it["file"].as_str().unwrap_or("plug-in");
    let size = it["size"].as_u64().ok_or("The archive doesn't give its size.")?;
    let sha = it["sha256"].as_str().ok_or("The archive doesn't give its SHA-256.")?;
    if path.contains("..") || path.starts_with('/') {
        return Err("A strange address in the archive's list.".into());
    }
    let dl = app.data_dir()?.join("downloads").join("archive").join(format!("{}-{}", &sha[..12.min(sha.len())], safe_name(file)));
    if !dl.exists() {
        evedit::download(&format!("{}/{}", evedit::files_base(app), path), &dl, size, sha)?;
    }
    let data = fs::read(&dl).map_err(|e| e.to_string())?;
    let name = it["name"].as_str().unwrap_or(file);
    let (bytes, ext, report) = if convert::is_ours(file, &data) {
        let ext = file.rsplit('.').next().unwrap_or("evn").to_lowercase();
        (data, ext, None)
    } else {
        let about = convert::About {
            name: name.to_string(),
            version: it["version"].as_str().map(str::to_string),
            author: it["author"].as_str().map(str::to_string),
            game: it["game"].as_str().unwrap_or("EV Nova").to_string(),
            category: it["category"].as_str().unwrap_or("Plugins").to_string(),
        };
        let m = convert::make(file, &data, sha, &about)?;
        (m.evn, "evn".to_string(), Some(m.report))
    };
    let ed = evedit::edition_for(it["game"].as_str().unwrap_or(""), current);
    let plugins = editions::edition_dir(&ed).join("Plugins");
    fs::create_dir_all(&plugins).map_err(|e| e.to_string())?;
    let mut inst = installed(app);
    // a version installed before goes
    if let Some(old) = inst.get(id) {
        if let (Some(e), Some(f)) = (old["edition"].as_str(), old["file"].as_str()) {
            let _ = editions::set_plugin(e, f, false);
            let _ = fs::remove_file(editions::edition_dir(e).join("Plugins").join(f));
        }
    }
    let mut out = format!("{}.{ext}", safe_name(name));
    let mut n = 2;
    while plugins.join(&out).exists() {
        out = format!("{} {n}.{ext}", safe_name(name));
        n += 1;
    }
    fs::write(plugins.join(&out), &bytes).map_err(|e| e.to_string())?;
    editions::set_plugin(&ed, &out, true)?;
    inst.insert(id.to_string(), json!({ "edition": ed, "file": out, "sha256": sha, "at": now() }));
    write_json(&installed_path(app)?, &Value::Object(inst))?;
    Ok(json!({ "id": id, "edition": ed, "file": out, "converted": report.is_some(), "report": report }))
}

/// Takes an installed item out of its Plugins folder.
pub fn remove(app: &dyn Env, id: &str) -> Result<Value, String> {
    let mut inst = installed(app);
    let old = inst.remove(id).ok_or("It isn't installed.")?;
    if let (Some(e), Some(f)) = (old["edition"].as_str(), old["file"].as_str()) {
        let _ = editions::set_plugin(e, f, false);
        let p = editions::edition_dir(e).join("Plugins").join(f);
        if p.exists() {
            fs::remove_file(&p).map_err(|e| e.to_string())?;
        }
    }
    write_json(&installed_path(app)?, &Value::Object(inst))?;
    Ok(json!({ "removed": id }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn added_items_go_last_and_newer_wins() {
        let index = json!({ "format": 1, "added_through": 5, "items": [
            { "id": "1891", "name": "A" },
            { "id": "red-cube", "name": "Old cube", "submitted": { "seq": 3 } },
            { "id": "kept", "name": "Kept", "submitted": { "seq": 5 } },
        ]});
        let added = json!({ "format": 1, "items": [
            { "id": "zeta", "name": "Z", "submitted": { "seq": 9 } },
            { "id": "red-cube", "name": "New cube", "submitted": { "seq": 6 } },
            { "id": "kept", "name": "Same as the release", "submitted": { "seq": 5 } },
            { "id": "alpha", "name": "A2", "submitted": { "seq": 7 } },
        ]});
        let m = merge(&index, &added);
        let names: Vec<&str> = m.iter().map(|i| i["name"].as_str().unwrap()).collect();
        assert_eq!(names, ["A", "New cube", "Kept", "A2", "Z"]);
        assert_eq!(m[1]["added"], true);
        assert!(m[2]["added"].is_null());
    }
}
