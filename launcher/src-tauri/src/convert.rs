//! Plug-ins as players bring them, made into EVN-Native's `.evn` (docs/PLAN.md, M5: "converts the
//! simple formats players bring"): a Windows `.rez`, a `.zip` (of `.rez` files, or of Mac files with
//! their `._` forks), BinHex (`.hqx`) or MacBinary (`.bin`). The same steps as the batch converter
//! (crates/evn-convert) for one download, with nothing to run: StuffIt and the like stay unopened.
//! An `.evn`, `.evo` or `.ev` is ours already and stays as it is.
//!
//! Also says what a plug-in does to the game: the resources it adds or replaces against the
//! game's own data files, and those it shares with the other plug-ins in the edition, so a player
//! trying a waiting plug-in sees what it changes and what it overlaps (site/design/spec.md,
//! "Reviewing: votes in the launcher").

use evfiles::evn::{self, Converted as EvnConverted, Entry, PluginJson, Source};
use evfiles::plugin::{classify, stand_in, What};
use evfiles::unpack::Unpacker;
use evfiles::{rez, MacFile, OsType, ResourceFile};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::Mutex;

/// What the player is told about a plug-in.
#[derive(Serialize, Deserialize, Clone, Default, Debug)]
pub struct Report {
    /// the file as it came
    pub source: String,
    /// the wrappers it came in, outermost first (`zip`, `binhex`, `macbinary`, `appledouble`...)
    pub via: Vec<String>,
    /// `rez` (kept as it was), `mac-resource-fork` (made into a `.rez`), `evn` (ours already)
    pub from: String,
    /// the files in the `.evn`, in load order (documents after)
    pub files: Vec<String>,
    /// resources by type
    pub resources: BTreeMap<String, usize>,
    pub total: usize,
    /// against the game's own data: resources it adds, and ones it replaces, by type
    pub changes: Option<Changes>,
    /// the other plug-ins in the edition holding resources of the same type and ID
    pub overlaps: Vec<Overlap>,
    /// the game can load it: it has Nova resources (or movies and music)
    pub playable: bool,
    pub notes: Vec<String>,
}

#[derive(Serialize, Deserialize, Clone, Default, Debug)]
pub struct Changes {
    pub added: BTreeMap<String, usize>,
    pub replaced: BTreeMap<String, usize>,
}

#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct Overlap {
    /// the other plug-in's name in the Plugins folder
    pub plugin: String,
    /// chosen to play
    pub on: bool,
    pub count: usize,
    /// by type, a few of the IDs
    pub types: BTreeMap<String, Vec<i16>>,
}

/// About the plug-in, for its `plugin.json`.
#[derive(Default, Clone)]
pub struct About {
    pub name: String,
    pub version: Option<String>,
    pub author: Option<String>,
    pub game: String,
    pub category: String,
}

pub struct Made {
    /// the `.evn`'s bytes
    pub evn: Vec<u8>,
    /// the resources inside, for comparing
    #[allow(dead_code)]
    pub keys: HashSet<(OsType, i16)>,
    pub report: Report,
}

const BY: &str = concat!("EV Nova launcher ", env!("CARGO_PKG_VERSION"));

/// Ours already: a zip with `plugin.json` at the top.
pub fn is_ours(name: &str, data: &[u8]) -> bool {
    let lower = name.to_lowercase();
    (lower.ends_with(".evn") || lower.ends_with(".evo") || lower.ends_with(".ev")) && evn::read(data).is_ok()
}

fn windows_safe(c: &str) -> String {
    let s: String = c.chars().map(|ch| if ch.is_control() || "\\:*?\"<>|".contains(ch) { '_' } else { ch }).collect();
    let s = s.trim_end_matches(['.', ' ']).to_string();
    if s.trim().is_empty() {
        "_".into()
    } else {
        s
    }
}

/// Drops folders every path shares (not `Nova Files` or `Nova Plug-ins`, which mean something to
/// the game), makes each part Windows-safe, and makes the paths unique ignoring case.
fn tidy_paths(paths: &[String]) -> Vec<String> {
    let mut parts: Vec<Vec<String>> = paths.iter().map(|p| p.split('/').map(str::to_string).collect()).collect();
    while let Some(first) = parts.first().and_then(|p| p.first()).cloned() {
        let meaningful = ["nova files", "nova plug-ins", "plug-ins"].contains(&first.to_lowercase().as_str());
        if meaningful || !parts.iter().all(|p| p.len() >= 2 && p[0] == first) {
            break;
        }
        for p in parts.iter_mut() {
            p.remove(0);
        }
    }
    let mut seen = HashSet::new();
    parts
        .into_iter()
        .map(|p| {
            let path = p.iter().map(|c| windows_safe(c)).collect::<Vec<_>>().join("/");
            let mut candidate = path.clone();
            let mut n = 2;
            while !seen.insert(candidate.to_lowercase()) {
                candidate = match path.rfind('.') {
                    Some(dot) if dot > 0 && !path[dot..].contains('/') => format!("{} {n}{}", &path[..dot], &path[dot..]),
                    _ => format!("{path} {n}"),
                };
                n += 1;
            }
            candidate
        })
        .collect()
}

fn keys_of(rf: &ResourceFile) -> impl Iterator<Item = (OsType, i16)> + '_ {
    rf.resources.iter().map(|r| (r.kind, r.id))
}

/// Makes one file into an `.evn`. Errors only when nothing in it is a plug-in the game can load.
pub fn make(file_name: &str, data: &[u8], sha256: &str, about: &About) -> Result<Made, String> {
    let mut report = Report { source: file_name.to_string(), ..Default::default() };
    let mut keys = HashSet::new();

    if is_ours(file_name, data) {
        let (plugin, entries) = evn::read(data).map_err(|e| format!("{file_name}: {e}"))?;
        report.from = "evn".into();
        report.files = plugin.files.clone();
        for e in &entries {
            if e.path.to_lowercase().ends_with(".rez") {
                match rez::read(&e.data) {
                    Ok(rf) => {
                        for r in &rf.resources {
                            *report.resources.entry(r.kind.text()).or_default() += 1;
                        }
                        keys.extend(keys_of(&rf));
                    }
                    Err(err) => report.notes.push(format!("{}: {err}", e.path)),
                }
            }
        }
        report.total = report.resources.values().sum();
        report.playable = !plugin.files.is_empty();
        return Ok(Made { evn: data.to_vec(), keys, report });
    }

    let u = Unpacker::new().unpack(MacFile::plain(file_name, data.to_vec()));
    report.notes.extend(u.problems.iter().cloned());
    for x in &u.unopened {
        report.notes.push(format!("{}: {} not opened ({}). Unpack it and zip what's inside.", x.path, x.kind.label(), x.why));
    }
    struct Plug {
        path: String,
        resources: ResourceFile,
        original: Option<Vec<u8>>,
        from_rez: bool,
    }
    let mut plugs: Vec<Plug> = Vec::new();
    let (mut media, mut docs): (Vec<(String, Vec<u8>)>, Vec<(String, Vec<u8>)>) = (Vec::new(), Vec::new());
    let mut via: Vec<String> = Vec::new();
    for leaf in u.leaves {
        for w in &leaf.via {
            if !via.iter().any(|v| v == w) {
                via.push(w.to_string());
            }
        }
        let stand = stand_in(&leaf.file);
        match classify(&leaf.file) {
            What::Rez { resources, repairs } => {
                if resources.is_empty() {
                    report.notes.push(format!("{}: a .rez with no resources; left out", leaf.path));
                    continue;
                }
                for r in &repairs {
                    report.notes.push(format!("{}: repaired: {r}", leaf.path));
                }
                let original = if repairs.is_empty() { Some(leaf.file.data) } else { None };
                plugs.push(Plug { path: leaf.path, resources, original, from_rez: true });
            }
            What::NovaFork { mut resources, warning } => {
                if let Some(w) = warning {
                    report.notes.push(format!("{}: {w}", leaf.path));
                }
                for c in rez::fit_names(&mut resources) {
                    report.notes.push(format!("{}: {c}", leaf.path));
                }
                if resources.is_empty() {
                    report.notes.push(format!("{}: a resource fork with no resources; left out", leaf.path));
                    continue;
                }
                plugs.push(Plug { path: leaf.path, resources, original: None, from_rez: false });
            }
            What::OtherGame { why, .. } => {
                report.notes.push(format!("{}: {why}; EV and EV Override plug-ins can't be played on Nova yet", leaf.path))
            }
            What::LostFork => report.notes.push(format!(
                "{}: {}",
                leaf.path,
                stand.unwrap_or_else(|| "0 bytes; a Mac file whose resource fork was lost".into())
            )),
            What::Pilot => report.notes.push(format!("{}: a Nova pilot (a saved game), not a plug-in; left out", leaf.path)),
            What::Media { ext } => {
                let path = if leaf.path.to_lowercase().ends_with(ext) { leaf.path } else { format!("{}{ext}", leaf.path) };
                media.push((path, leaf.file.data));
            }
            What::Document => docs.push((leaf.path, leaf.file.data)),
            What::Program => report.notes.push(format!("{}: a program; left out", leaf.path)),
            What::Junk => {}
            What::Broken(why) => report.notes.push(format!("{}: {why}", leaf.path)),
        }
    }
    // the same plug-in twice (a Mac copy and a Windows one): keep one
    plugs.sort_by_key(|p| !p.from_rez);
    let mut seen: HashMap<String, String> = HashMap::new();
    plugs.retain(|p| {
        let digest = p.resources.digest();
        if let Some(first) = seen.get(&digest) {
            report.notes.push(format!("{}: the same resources as {first}; left out", p.path));
            return false;
        }
        seen.insert(digest, p.path.clone());
        true
    });
    if plugs.is_empty() && media.is_empty() {
        return Err(if report.notes.is_empty() {
            format!("{file_name}: nothing in it is an EV Nova plug-in.")
        } else {
            format!("{file_name}: nothing in it is an EV Nova plug-in the game can load. {}", report.notes.join(" "))
        });
    }

    // the .rez files in load order, then movies and music, then documents
    let mut raw: Vec<String> = plugs
        .iter()
        .map(|p| if !p.from_rez && !p.path.to_lowercase().ends_with(".rez") { format!("{}.rez", p.path) } else { p.path.clone() })
        .collect();
    raw.extend(media.iter().map(|(p, _)| p.clone()));
    raw.extend(docs.iter().map(|(p, _)| p.clone()));
    let tc = raw.iter().any(|p| p.split('/').any(|c| c.eq_ignore_ascii_case("Nova Files")));
    let paths = tidy_paths(&raw);
    let (rez_paths, rest) = paths.split_at(plugs.len());
    let (media_paths, doc_paths) = rest.split_at(media.len());
    let mut order: Vec<usize> = (0..plugs.len()).collect();
    order.sort_by_key(|&i| rez_paths[i].to_lowercase());
    let mut entries: Vec<Entry> = Vec::new();
    for &i in &order {
        let data = plugs[i].original.clone().unwrap_or_else(|| rez::write(&plugs[i].resources));
        entries.push(Entry { path: rez_paths[i].clone(), data });
    }
    let mut m: Vec<(String, Vec<u8>)> = media_paths.iter().cloned().zip(media.into_iter().map(|(_, d)| d)).collect();
    m.sort_by_key(|(p, _)| p.to_lowercase());
    let mut dc: Vec<(String, Vec<u8>)> = doc_paths.iter().cloned().zip(docs.into_iter().map(|(_, d)| d)).collect();
    dc.sort_by_key(|(p, _)| p.to_lowercase());
    report.files = entries.iter().map(|e| e.path.clone()).chain(m.iter().map(|(p, _)| p.clone())).collect();
    entries.extend(m.into_iter().map(|(path, data)| Entry { path, data }));
    entries.extend(dc.into_iter().map(|(path, data)| Entry { path, data }));

    report.from = if plugs.is_empty() {
        "media"
    } else if plugs.iter().any(|p| !p.from_rez) {
        "mac-resource-fork"
    } else {
        "rez"
    }
    .into();
    report.via = via.clone();
    for p in &plugs {
        for r in &p.resources.resources {
            *report.resources.entry(r.kind.text()).or_default() += 1;
        }
        keys.extend(keys_of(&p.resources));
    }
    report.total = report.resources.values().sum();
    report.playable = true;

    let plugin = PluginJson {
        format: evn::FORMAT,
        name: if about.name.is_empty() { stem(file_name) } else { about.name.clone() },
        version: about.version.clone().filter(|v| !v.is_empty()),
        author: about.author.clone().filter(|a| !a.is_empty()),
        game: if about.game.is_empty() { "EV Nova".into() } else { about.game.clone() },
        game_min_version: None,
        category: if about.category.is_empty() { "Plugins".into() } else { about.category.clone() },
        tc,
        files: report.files.clone(),
        source: Some(Source { ambrosia_id: None, file: file_name.to_string(), sha256: sha256.to_string() }),
        converted: Some(EvnConverted { from: report.from.clone(), by: BY.into(), status: "converted".into(), via }),
    };
    let evn = evn::write(&plugin, &entries).map_err(|e| format!("writing the .evn: {e}"))?;
    Ok(Made { evn, keys, report })
}

/// A file name without its extensions (`Foo.rez.hqx` -> `Foo`).
pub fn stem(name: &str) -> String {
    let mut s = name.to_string();
    for _ in 0..3 {
        match s.rfind('.') {
            Some(i) if i > 0 && s.len() - i <= 5 => s.truncate(i),
            _ => break,
        }
    }
    s
}

// --- what it changes, what it overlaps ---------------------------------------------------------

/// The game's own data files' resources, by folder (read once).
static BASE: Mutex<Option<(PathBuf, HashSet<(OsType, i16)>)>> = Mutex::new(None);

/// The resources in the game's own `Nova Files` (Windows `.rez`), or None when there's no such
/// folder to compare with.
fn base(game_dir: &Path) -> Option<HashSet<(OsType, i16)>> {
    let dir = ["Nova Files", "Nova files", "nova files"].iter().map(|n| game_dir.join(n)).find(|p| p.is_dir())?;
    let mut cached = BASE.lock().unwrap();
    if let Some((d, set)) = cached.as_ref() {
        if *d == dir {
            return Some(set.clone());
        }
    }
    let mut set = HashSet::new();
    for e in fs::read_dir(&dir).ok()?.flatten() {
        let p = e.path();
        if p.extension().is_some_and(|x| x.eq_ignore_ascii_case("rez")) {
            if let Ok(rf) = fs::read(&p).map_err(|e| e.to_string()).and_then(|d| rez::read(&d).map_err(|e| e.to_string())) {
                set.extend(keys_of(&rf));
            }
        }
    }
    *cached = Some((dir, set.clone()));
    Some(set)
}

/// The resources of one plug-in in a Plugins folder: a `.rez`, a zip (`.zip`, `.evn`, `.evo`,
/// `.ev`) of them, or a folder of them.
pub fn plugin_keys(path: &Path) -> HashSet<(OsType, i16)> {
    let mut set = HashSet::new();
    let lower = path.to_string_lossy().to_lowercase();
    if path.is_dir() {
        for e in fs::read_dir(path).into_iter().flatten().flatten() {
            set.extend(plugin_keys(&e.path()));
        }
    } else if lower.ends_with(".rez") {
        if let Ok(rf) = fs::read(path).map_err(|e| e.to_string()).and_then(|d| rez::read(&d).map_err(|e| e.to_string())) {
            set.extend(keys_of(&rf));
        }
    } else if [".zip", ".evn", ".evo", ".ev"].iter().any(|x| lower.ends_with(x)) {
        let Ok(f) = fs::File::open(path) else { return set };
        let Ok(mut z) = zip::ZipArchive::new(f) else { return set };
        for i in 0..z.len() {
            let Ok(mut e) = z.by_index(i) else { continue };
            if !e.name().to_lowercase().ends_with(".rez") || e.size() > 512 << 20 {
                continue;
            }
            let mut d = Vec::new();
            if std::io::Read::read_to_end(&mut e, &mut d).is_ok() {
                if let Ok(rf) = rez::read(&d) {
                    set.extend(keys_of(&rf));
                }
            }
        }
    }
    set
}

/// Fills in the report's changes (against the game in game_dir) and overlaps (against the other
/// plug-ins in plugins_dir; `skip` is the plug-in's own file there, if it's been put there).
pub fn compare(report: &mut Report, keys: &HashSet<(OsType, i16)>, game_dir: Option<&Path>, plugins_dir: &Path, chosen: &[String], skip: Option<&str>) {
    if let Some(base) = game_dir.and_then(base) {
        let mut c = Changes::default();
        for k in keys {
            let side = if base.contains(k) { &mut c.replaced } else { &mut c.added };
            *side.entry(k.0.text()).or_default() += 1;
        }
        report.changes = Some(c);
    }
    report.overlaps.clear();
    let mut names: Vec<String> = fs::read_dir(plugins_dir)
        .into_iter()
        .flatten()
        .flatten()
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| !n.starts_with('.') && Some(n.as_str()) != skip)
        .collect();
    names.sort_by_key(|n| n.to_lowercase());
    for n in names {
        let theirs = plugin_keys(&plugins_dir.join(&n));
        let mut shared: Vec<&(OsType, i16)> = keys.iter().filter(|k| theirs.contains(k)).collect();
        if shared.is_empty() {
            continue;
        }
        shared.sort_by_key(|k| (k.0.text(), k.1));
        let mut types: BTreeMap<String, Vec<i16>> = BTreeMap::new();
        for k in &shared {
            let ids = types.entry(k.0.text()).or_default();
            if ids.len() < 8 {
                ids.push(k.1);
            }
        }
        report.overlaps.push(Overlap { on: chosen.contains(&n), plugin: n, count: shared.len(), types });
    }
    report.overlaps.sort_by_key(|o| (!o.on, std::cmp::Reverse(o.count)));
}

#[cfg(test)]
mod tests {
    use super::*;
    use evfiles::Resource;

    fn sample_rez() -> Vec<u8> {
        let mut rf = ResourceFile::default();
        rf.resources.push(Resource::new(OsType::parse("shïp").unwrap(), 128, "Shuttle", vec![0; 16]));
        rf.resources.push(Resource::new(OsType::parse("shïp").unwrap(), 900, "New ship", vec![1; 16]));
        rez::write(&rf)
    }

    #[test]
    fn rez_becomes_evn_byte_for_byte() {
        let data = sample_rez();
        let m = make("Test Plug.rez", &data, "00", &About { name: "Test".into(), ..Default::default() }).unwrap();
        assert_eq!(m.report.from, "rez");
        assert_eq!(m.report.files, vec!["Test Plug.rez".to_string()]);
        assert_eq!(m.report.total, 2);
        let (pj, entries) = evn::read(&m.evn).unwrap();
        assert_eq!(pj.name, "Test");
        assert_eq!(entries.iter().find(|e| e.path == "Test Plug.rez").unwrap().data, data);
        // made again, the same bytes
        let again = make("Test Plug.rez", &data, "00", &About { name: "Test".into(), ..Default::default() }).unwrap();
        assert_eq!(again.evn, m.evn);
        assert!(is_ours("x.evn", &m.evn));
    }

    #[test]
    fn zip_of_a_folder_loses_its_folder() {
        let data = sample_rez();
        let z = evn::write_stored_zip(&[("My Plug/My Plug.rez".into(), data.clone(), std::time::UNIX_EPOCH), ("My Plug/Read Me.txt".into(), b"hi".to_vec(), std::time::UNIX_EPOCH)]).unwrap();
        let m = make("My Plug.zip", &z, "00", &About::default()).unwrap();
        assert_eq!(m.report.files, vec!["My Plug.rez".to_string()]);
        assert!(m.report.via.contains(&"zip".to_string()));
        let (_, entries) = evn::read(&m.evn).unwrap();
        assert!(entries.iter().any(|e| e.path == "Read Me.txt"));
    }

    #[test]
    fn nothing_playable_is_an_error() {
        assert!(make("notes.zip", &evn::write_stored_zip(&[("a.txt".into(), b"hello".to_vec(), std::time::UNIX_EPOCH)]).unwrap(), "00", &About::default()).is_err());
    }

    #[test]
    fn overlaps_and_changes() {
        let dir = std::env::temp_dir().join(format!("evn-convert-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(dir.join("game/Nova Files")).unwrap();
        fs::create_dir_all(dir.join("Plugins")).unwrap();
        let mut base = ResourceFile::default();
        base.resources.push(Resource::new(OsType::parse("shïp").unwrap(), 128, "Shuttle", vec![9; 16]));
        fs::write(dir.join("game/Nova Files/Nova Data 1.rez"), rez::write(&base)).unwrap();
        let mut other = ResourceFile::default();
        other.resources.push(Resource::new(OsType::parse("shïp").unwrap(), 900, "Theirs", vec![2; 16]));
        fs::write(dir.join("Plugins/Other.rez"), rez::write(&other)).unwrap();
        let mut m = make("Test.rez", &sample_rez(), "00", &About::default()).unwrap();
        compare(&mut m.report, &m.keys, Some(&dir.join("game")), &dir.join("Plugins"), &["Other.rez".into()], None);
        let c = m.report.changes.as_ref().unwrap();
        assert_eq!(c.replaced.get("shïp"), Some(&1));
        assert_eq!(c.added.get("shïp"), Some(&1));
        assert_eq!(m.report.overlaps.len(), 1);
        assert_eq!(m.report.overlaps[0].plugin, "Other.rez");
        assert!(m.report.overlaps[0].on);
        assert_eq!(m.report.overlaps[0].types["shïp"], vec![900]);
        let _ = fs::remove_dir_all(&dir);
    }
}
