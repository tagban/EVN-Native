//! evn-convert: turns a folder of EV Nova add-on downloads into `.evn` files and an `index.json`.
//!
//! ```text
//! evn-convert <downloads> <output> [--index "EVN Addons.html"] [--nova-files <dir>] [--unar <path> | --no-unar] [--only <text>]
//! ```
//!
//! `<downloads>` holds one folder per category (`Plugins`, `Cheats`, `Guides`, `Utilities`,
//! `Misc`), as Ambrosia's archive is laid out. Each file or folder in them is one item. Each item
//! that holds a Nova plug-in becomes `<output>/<category>/<name>.evn`, except a utility (kept as it
//! was) or a guide without game data; every item gets an entry in `<output>/index.json`, with its
//! status. See docs/plugin-format.md section 6.
//!
//! The downloads are only read. StuffIt and the like are unpacked by `unar` into a scratch folder
//! inside `<output>`, which is removed afterwards. Nothing from a download is run.

mod ambrosia;
mod picture;
mod unar;

use evfiles::evn::{self, Converted, Entry as EvnEntry, PluginJson, Source};
use evfiles::plugin::{What, classify, stand_in};
use evfiles::sniff::sniff;
use evfiles::unpack::{Leaf, Unopened, Unpacker};
use evfiles::{MacFile, OsType, ResourceFile, nova, rez, sha256_hex};
use serde::Serialize;
use std::collections::{BTreeMap, HashMap, HashSet};
use std::path::{Path, PathBuf};

const BY: &str = concat!("evn-convert ", env!("CARGO_PKG_VERSION"));
const GAME: &str = "EV Nova";

struct Args {
    input: PathBuf,
    output: PathBuf,
    index: Option<PathBuf>,
    nova_files: Option<PathBuf>,
    unar: Option<PathBuf>,
    no_unar: bool,
    only: Option<String>,
    explain: Vec<PathBuf>,
    /// Where `--explain` lets unar unpack (a new folder under `generated/`).
    work: Option<PathBuf>,
}

fn usage() -> ! {
    eprintln!(
        "usage: evn-convert <downloads> <output> [--index <saved index page>] [--nova-files <dir>] [--unar <path> | --no-unar] [--only <text>]\n       evn-convert --explain <file>... [--work <dir>]   (what a download unpacks to, and what each file is;\n                                   unar unpacks StuffIt and the like into <dir>, a new folder under generated/)"
    );
    std::process::exit(2)
}

fn parse_args() -> Args {
    let mut pos = Vec::new();
    let mut a = Args {
        input: PathBuf::new(),
        output: PathBuf::new(),
        index: None,
        nova_files: None,
        unar: None,
        no_unar: false,
        only: None,
        explain: Vec::new(),
        work: None,
    };
    let mut explain = false;
    let mut it = std::env::args().skip(1);
    while let Some(arg) = it.next() {
        let mut val = || it.next().unwrap_or_else(|| usage());
        match arg.as_str() {
            "--index" => a.index = Some(val().into()),
            "--nova-files" => a.nova_files = Some(val().into()),
            "--unar" => a.unar = Some(val().into()),
            "--no-unar" => a.no_unar = true,
            "--only" => a.only = Some(val()),
            "--work" => a.work = Some(val().into()),
            "--explain" => explain = true,
            "-h" | "--help" => usage(),
            s if s.starts_with("--") => usage(),
            _ => pos.push(PathBuf::from(arg)),
        }
    }
    if explain {
        a.explain = pos;
        if a.explain.is_empty() {
            usage();
        }
        return a;
    }
    if pos.len() != 2 {
        usage();
    }
    a.output = pos.pop().unwrap();
    a.input = pos.pop().unwrap();
    a
}

// ---------------------------------------------------------------------------------------------
// index.json

#[derive(Serialize)]
struct Index {
    format: u32,
    game: &'static str,
    converter: &'static str,
    summary: Summary,
    items: Vec<Item>,
}

#[derive(Serialize, Default)]
struct Summary {
    items: usize,
    by_status: BTreeMap<String, usize>,
    by_category: BTreeMap<String, BTreeMap<String, usize>>,
    /// What the downloads that are zips hold, per category: the survey in docs/PLAN.md.
    zips: BTreeMap<String, ZipSurvey>,
}

#[derive(Serialize, Default, Clone)]
struct ZipSurvey {
    zips: usize,
    with_rez: usize,
    with_appledouble_forks: usize,
    with_nested_mac_archives: usize,
    with_lost_forks: usize,
}

#[derive(Serialize, Default)]
struct Item {
    /// The item's id, always a string: its Ambrosia add-on number (the number its file name starts
    /// with), or for an item without one, a slug of its name ([`slug`]).
    id: String,
    name: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    description: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    author: Option<String>,
    category: String,
    game: &'static str,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    tc: bool,
    status: &'static str,
    /// The `.evn`'s name. It's written to `<category>/<file>` beside index.json.
    #[serde(skip_serializing_if = "Option::is_none")]
    file: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    size: Option<usize>,
    #[serde(skip_serializing_if = "Option::is_none")]
    sha256: Option<String>,
    /// Its address under the files host ([`archive_path`]), when it's offered.
    #[serde(skip_serializing_if = "Option::is_none")]
    path: Option<String>,
    /// Its picture in the library, made from the graphics it brings itself ([`picture::pick`]).
    #[serde(skip_serializing_if = "Option::is_none")]
    picture: Option<PictureOut>,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    files: Vec<String>,
    /// Resources by type, over all its `.rez` files.
    #[serde(skip_serializing_if = "BTreeMap::is_empty")]
    resources: BTreeMap<String, usize>,
    #[serde(skip_serializing_if = "Option::is_none")]
    changes: Option<Changes>,
    source: ItemSource,
    #[serde(skip_serializing_if = "Option::is_none")]
    converted: Option<ItemConverted>,
    #[serde(skip_serializing_if = "Option::is_none")]
    ambrosia: Option<AmbrosiaInfo>,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    unopened: Vec<UnopenedOut>,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    notes: Vec<String>,
}

/// Against the game's own Nova Files: resources it adds, and resources it replaces.
#[derive(Serialize, Default)]
struct Changes {
    added: BTreeMap<String, usize>,
    replaced: BTreeMap<String, usize>,
}

#[derive(Serialize, Default)]
struct ItemSource {
    #[serde(skip_serializing_if = "Option::is_none")]
    ambrosia_id: Option<u32>,
    file: String,
    size: u64,
    sha256: String,
    /// The original's address under the files host ([`archive_path`]), when it's offered: left out
    /// when it holds nothing (no file in it but empty ones and stand-ins).
    #[serde(skip_serializing_if = "Option::is_none")]
    path: Option<String>,
    /// The original is a zip the converter made of a download that was a folder (its files stored
    /// as they are, so each is byte for byte), written to `originals/<category>/<file>` beside
    /// index.json. `file`, `size` and `sha256` are the zip's.
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    zipped: bool,
    /// What the download is: `zip`, `binhex`, `stuffit5`, `rez`, `folder`...
    kind: String,
    /// What was found inside: `rez` (Windows .rez files), `appledouble` (Mac forks kept as `._`
    /// files), `nested-archive` (another Mac archive inside), `lost-fork` (Mac files that lost
    /// their forks).
    #[serde(skip_serializing_if = "Vec::is_empty")]
    holds: Vec<&'static str>,
    /// For a plug-in Ambrosia had in parts: each part's own download, in order. The original is a
    /// zip of them (`zipped`, `kind` "parts").
    #[serde(skip_serializing_if = "Vec::is_empty")]
    parts: Vec<PartOut>,
}

/// One part of a plug-in Ambrosia had in several downloads.
#[derive(Serialize)]
struct PartOut {
    #[serde(skip_serializing_if = "Option::is_none")]
    ambrosia_id: Option<u32>,
    name: String,
    file: String,
    size: u64,
    sha256: String,
    kind: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    ambrosia: Option<AmbrosiaInfo>,
}

/// A plug-in's picture: a small PNG written to `pictures/<file>` beside index.json.
#[derive(Serialize)]
struct PictureOut {
    file: String,
    /// Its address under the files host ([`archive_path`]).
    path: String,
    width: usize,
    height: usize,
    size: usize,
    sha256: String,
    /// What it shows: `shipyard`, `ship`, `planet`, `outfit` or `target`.
    of: &'static str,
    /// The resource it was made from, such as `PICT 5282`.
    from: String,
}

#[derive(Serialize)]
struct ItemConverted {
    from: String,
    by: &'static str,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    via: Vec<String>,
}

#[derive(Serialize, Clone)]
struct AmbrosiaInfo {
    category: String,
    size: String,
    date: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    rating: Option<f64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    votes: Option<u32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    downloads: Option<u32>,
}

#[derive(Serialize)]
struct UnopenedOut {
    path: String,
    kind: &'static str,
    size: usize,
    why: String,
}

// ---------------------------------------------------------------------------------------------
// Where the files live (site/design/spec.md, "Where the files live")

/// The game's folder in the archive's addresses.
const GAME_DIR: &str = "evn";

/// Utilities are kept as they were downloaded, status `asis`, with no file of ours, even those
/// holding game data (the owner, 2026-12-01).
const AS_IS: [&str; 1] = ["Utilities"];

/// Guides are read in the library, status `page`, and get a file of ours only when they hold Nova's
/// game data ([`nova::DATA_TYPES`]), such as a tutorial's example plug-ins; their own dialogs,
/// templates or pictures don't count.
const PAGES: [&str; 1] = ["Guides"];

/// Total conversions EVN-Native plays as games of their own, from their newer 1.1.6 builds: their
/// Nova versions offer only the original, and stay marked as TCs (the owner, 2026-12-01).
const PLAYED_AS_GAMES: [(&str, &str); 2] = [("1584", "EV Classic"), ("1590", "EV Override")];

/// A file name as it goes in an address: characters other than ASCII letters, digits, `.`, `-` and
/// `_` become `_`, one for each character. (The download is still saved under its real name.)
fn url_safe(name: &str) -> String {
    let s: String = name
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | '_') {
                c
            } else {
                '_'
            }
        })
        .collect();
    if s.chars().all(|c| c == '.') {
        format!("_{s}") // never `.` or `..`
    } else {
        s
    }
}

/// `archive/<game>/<item id>/<first 12 hex digits of SHA-256>/<file name>`, relative to the files
/// host. An address always serves the same bytes; a new version gets a new address.
fn archive_path(id: &str, sha256: &str, name: &str) -> String {
    format!(
        "archive/{GAME_DIR}/{id}/{}/{}",
        &sha256[..12.min(sha256.len())],
        url_safe(name)
    )
}

/// The id of an item with no Ambrosia number: its name in lower case, with each run of characters
/// other than ASCII letters and digits turned into `-`, and none at either end. Without a letter, it
/// gets `item-` in front, so it can't be taken for a number.
fn slug(name: &str) -> String {
    let mut s = String::new();
    for c in name.chars().flat_map(char::to_lowercase) {
        if c.is_ascii_lowercase() || c.is_ascii_digit() {
            s.push(c);
        } else if !s.is_empty() && !s.ends_with('-') {
            s.push('-');
        }
    }
    let s = s.trim_end_matches('-');
    if s.chars().any(|c| c.is_ascii_lowercase()) {
        s.to_string()
    } else if s.is_empty() {
        "item".into()
    } else {
        format!("item-{s}")
    }
}

// ---------------------------------------------------------------------------------------------
// Reading the downloads

#[derive(Clone)]
struct Download {
    category: String,
    path: PathBuf,
    file_name: String,
    /// A plug-in Ambrosia had in parts: every part, in order, the first being this one
    /// ([`join_parts`]). Empty for any other download.
    parts: Vec<Download>,
    /// Found before converting it: an unzipped copy of a part, left out.
    notes: Vec<String>,
}

impl Download {
    fn new(category: String, path: PathBuf, file_name: String) -> Download {
        Download {
            category,
            path,
            file_name,
            parts: Vec::new(),
            notes: Vec::new(),
        }
    }
}

fn list_downloads(input: &Path) -> std::io::Result<Vec<Download>> {
    let mut out = Vec::new();
    let mut top: Vec<_> = std::fs::read_dir(input)?.collect::<std::io::Result<_>>()?;
    top.sort_by_key(|e| e.file_name());
    for cat in top {
        let cat_name = cat.file_name().to_string_lossy().to_string();
        if cat_name.starts_with('.') {
            continue;
        }
        if !cat.file_type()?.is_dir() {
            out.push(Download::new("Other".into(), cat.path(), cat_name));
            continue;
        }
        let mut items: Vec<_> = std::fs::read_dir(cat.path())?.collect::<std::io::Result<_>>()?;
        items.sort_by_key(|e| e.file_name());
        for e in items {
            let name = e.file_name().to_string_lossy().to_string();
            if name.starts_with('.') {
                continue;
            }
            out.push(Download::new(cat_name.clone(), e.path(), name));
        }
    }
    Ok(out)
}

/// A file as the Mac has it: on macOS, its own resource fork too (files players bring may have one).
fn read_mac_file(path: &Path, name: String) -> std::io::Result<MacFile> {
    let data = std::fs::read(path)?;
    #[cfg(target_os = "macos")]
    let rsrc = std::fs::read(path.join("..namedfork/rsrc")).unwrap_or_default();
    #[cfg(not(target_os = "macos"))]
    let rsrc = Vec::new();
    Ok(MacFile {
        name,
        data,
        rsrc,
        ..Default::default()
    })
}

/// A download's files (with their paths), its size, its SHA-256 and what kind of file it is; and for
/// a folder, the zip it's offered as ([`evn::write_stored_zip`]), whose size and SHA-256 those are.
type Read = (Vec<(String, MacFile)>, u64, String, String, Option<Vec<u8>>);

fn read_download(d: &Download) -> std::io::Result<Read> {
    if !d.path.is_dir() {
        let f = read_mac_file(&d.path, d.file_name.clone())?;
        let kind = if f.data.is_empty() {
            "empty"
        } else {
            sniff(&f.name, &f.data).label()
        };
        let (size, sha) = (f.data.len() as u64, sha256_hex(&f.data));
        return Ok((vec![(d.file_name.clone(), f)], size, sha, kind.into(), None));
    }
    let mut files = Vec::new();
    // The zip: paths inside the folder, sorted, each file dated by its modification time, without
    // the Finder's `.DS_Store`.
    let mut zip_files = Vec::new();
    let top = d.file_name.len() + 1;
    let mut stack = vec![(d.path.clone(), d.file_name.clone())];
    while let Some((dir, rel)) = stack.pop() {
        let mut entries: Vec<_> = std::fs::read_dir(&dir)?.collect::<std::io::Result<_>>()?;
        entries.sort_by_key(|e| e.file_name());
        for e in entries {
            let name = e.file_name().to_string_lossy().to_string();
            let path = format!("{rel}/{name}");
            let ft = e.file_type()?;
            if ft.is_dir() {
                stack.push((e.path(), path));
            } else if ft.is_file() {
                let f = read_mac_file(&e.path(), name.clone())?;
                if name != ".DS_Store" {
                    let modified = e.metadata()?.modified()?;
                    zip_files.push((path[top..].to_string(), f.data.clone(), modified));
                }
                files.push((path, f));
            }
        }
    }
    files.sort_by(|a, b| a.0.cmp(&b.0));
    zip_files.sort_by(|a, b| a.0.cmp(&b.0));
    let zip =
        evn::write_stored_zip(&zip_files).map_err(|e| std::io::Error::other(e.to_string()))?;
    let (size, sha) = (zip.len() as u64, sha256_hex(&zip));
    Ok((files, size, sha, "folder".into(), Some(zip)))
}

// ---------------------------------------------------------------------------------------------
// Naming files inside the .evn

/// A path component Windows accepts, so the unpacked `.evn` works in CE on Windows.
fn windows_safe(c: &str) -> String {
    let s: String = c
        .chars()
        .map(|ch| {
            if ch.is_control() || "\\:*?\"<>|".contains(ch) {
                '_'
            } else {
                ch
            }
        })
        .collect();
    // Windows drops trailing dots and spaces. Leading spaces stay: Nova loads plug-ins in name
    // order, and authors used them to load first (a plug-in named only spaces, then `.rez`).
    let s = s.trim_end_matches(['.', ' ']).to_string();
    if s.trim().is_empty() { "_".into() } else { s }
}

fn with_suffix(path: &str, n: usize) -> String {
    let (dir, base) = match path.rfind('/') {
        Some(i) => (&path[..=i], &path[i + 1..]),
        None => ("", path),
    };
    match base.rfind('.') {
        Some(dot) if dot > 0 => format!("{dir}{} {n}{}", &base[..dot], &base[dot..]),
        _ => format!("{dir}{base} {n}"),
    }
}

/// Strips folders every path shares (except `Nova Files` and `Nova Plug-ins`, which mean something
/// to the game), makes each part Windows-safe, and makes the paths unique ignoring case.
fn tidy_paths(paths: &[String]) -> Vec<String> {
    let mut parts: Vec<Vec<String>> = paths
        .iter()
        .map(|p| p.split('/').map(str::to_string).collect())
        .collect();
    strip_shared_folders(&mut parts);
    let mut seen = HashSet::new();
    parts
        .into_iter()
        .map(|p| {
            let path = p
                .iter()
                .map(|c| windows_safe(c))
                .collect::<Vec<_>>()
                .join("/");
            let mut candidate = path.clone();
            let mut n = 2;
            while !seen.insert(candidate.to_lowercase()) {
                candidate = with_suffix(&path, n);
                n += 1;
            }
            candidate
        })
        .collect()
}

/// Drops the folders every path shares, except `Nova Files` and `Nova Plug-ins`.
fn strip_shared_folders(parts: &mut [Vec<String>]) {
    while let Some(first) = parts.first().and_then(|p| p.first()).cloned() {
        let meaningful =
            ["nova files", "nova plug-ins", "plug-ins"].contains(&first.to_lowercase().as_str());
        if meaningful || !parts.iter().all(|p| p.len() >= 2 && p[0] == first) {
            break;
        }
        for p in parts.iter_mut() {
            p.remove(0);
        }
    }
}

/// Paths from a plug-in's parts, each part's shared folders dropped on their own (`Colosseum 1.2
/// Part 1/CTC Base.rez` and `Colosseum 1.2 Part 2/CTC Graphics.rez` become `CTC Base.rez` and
/// `CTC Graphics.rez`), in the order given. For a single download, that's [`tidy_paths`]' own step.
fn strip_each_part(paths: &[(usize, String)]) -> Vec<String> {
    let mut out: Vec<String> = paths.iter().map(|(_, p)| p.clone()).collect();
    let mut part_ids: Vec<usize> = paths.iter().map(|(i, _)| *i).collect();
    part_ids.sort_unstable();
    part_ids.dedup();
    for part in part_ids {
        let at: Vec<usize> = (0..paths.len()).filter(|&k| paths[k].0 == part).collect();
        let mut parts: Vec<Vec<String>> = at
            .iter()
            .map(|&k| paths[k].1.split('/').map(str::to_string).collect())
            .collect();
        strip_shared_folders(&mut parts);
        for (&k, p) in at.iter().zip(parts) {
            out[k] = p.join("/");
        }
    }
    out
}

fn looks_like_archive_name(name: &str) -> bool {
    let lower = name.to_lowercase();
    [".hqx", ".bin", ".sit", ".sitx", ".sea", ".zip", ".cpt"]
        .iter()
        .any(|e| lower.ends_with(e))
}

/// The output name: the download's name without its wrapper extensions.
fn stem(file_name: &str) -> String {
    let exts = [
        ".hqx", ".bin", ".sit", ".sitx", ".sea", ".zip", ".cpt", ".rez", ".gz", ".dmg", ".rar",
        ".7z", ".macbin",
    ];
    let mut s = file_name.to_string();
    loop {
        let lower = s.to_lowercase();
        match exts
            .iter()
            .find(|e| lower.ends_with(*e) && s.len() > e.len())
        {
            Some(e) => s.truncate(s.len() - e.len()),
            None => break,
        }
    }
    windows_safe(s.trim())
}

// ---------------------------------------------------------------------------------------------
// Plug-ins in parts

/// For a download named as one part of several (`1475_Ashen_Galaxy_part_1.zip`,
/// `2131_Unity_Part1.sit.hqx`, a folder `Colosseum 1.2 Part 1`): the name before "part", without
/// the Ambrosia number, in lower case with `_` as a space; and the part's number.
fn part_of(file_name: &str) -> Option<(String, u32)> {
    let s = stem(file_name);
    let s = match s.split_once('_') {
        Some((n, rest)) if !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit()) => rest,
        _ => s.as_str(),
    };
    let re = regex::Regex::new(r"(?i)^(.+?)[ _-]+part[ _-]*(\d+)$").unwrap();
    let c = re.captures(s)?;
    let key = c[1]
        .replace('_', " ")
        .split_whitespace()
        .collect::<Vec<_>>()
        .join(" ")
        .to_lowercase();
    Some((key, c[2].parse().ok()?))
}

/// A name without its "part N" and anything after: `Ashen Galaxy part 1` becomes `Ashen Galaxy`,
/// `Unity Part1.sit` becomes `Unity`.
fn without_part(name: &str) -> String {
    let re = regex::Regex::new(r"(?i)[ _-]+part[ _-]*\d+\b.*$").unwrap();
    let s = re.replace(name, "").trim().to_string();
    if s.is_empty() { name.to_string() } else { s }
}

/// Joins a plug-in Ambrosia had in several numbered downloads, named "... part 1", "... part 2"
/// and so on in one category, into one download whose `parts` they are. An unnumbered folder named
/// like one of the parts and holding the same files (an unzipped copy) is left out, with a note.
fn join_parts(downloads: Vec<Download>, ctx: &mut Ctx) -> Vec<Download> {
    let mut groups: BTreeMap<(String, String), Vec<(u32, usize)>> = BTreeMap::new();
    for (i, d) in downloads.iter().enumerate() {
        if ambrosia::number(&d.file_name).is_some()
            && !d.path.is_dir()
            && let Some((key, n)) = part_of(&d.file_name)
        {
            groups
                .entry((d.category.clone(), key))
                .or_default()
                .push((n, i));
        }
    }
    groups.retain(|_, members| {
        members.sort_unstable();
        members.len() >= 2
            && members
                .iter()
                .enumerate()
                .all(|(k, &(n, _))| n as usize == k + 1)
    });
    let mut joined: HashMap<usize, Download> = HashMap::new();
    let mut left_out: HashSet<usize> = HashSet::new();
    for ((category, key), members) in &groups {
        let parts: Vec<Download> = members.iter().map(|&(_, i)| downloads[i].clone()).collect();
        let mut d = parts[0].clone();
        for &(_, i) in &members[1..] {
            left_out.insert(i);
        }
        for (j, copy) in downloads.iter().enumerate() {
            let Some((copy_key, n)) = part_of(&copy.file_name) else {
                continue;
            };
            if copy.category != *category
                || copy_key != *key
                || !copy.path.is_dir()
                || ambrosia::number(&copy.file_name).is_some()
            {
                continue;
            }
            let Some(part) = parts.get(n as usize - 1).filter(|_| n >= 1) else {
                continue;
            };
            if same_contents(part, copy, ctx) {
                left_out.insert(j);
                d.notes.push(format!(
                    "the folder {:?} beside it is an unzipped copy of part {n} ({}); left out",
                    copy.file_name, part.file_name
                ));
            }
        }
        d.parts = parts;
        joined.insert(members[0].1, d);
    }
    downloads
        .into_iter()
        .enumerate()
        .filter(|(i, _)| !left_out.contains(i))
        .map(|(i, d)| joined.remove(&i).unwrap_or(d))
        .collect()
}

/// Whether two downloads unpack to the same files (paths, data and forks), the Finder's
/// `.DS_Store` aside.
fn same_contents(a: &Download, b: &Download, ctx: &mut Ctx) -> bool {
    match (leaf_digest(a, ctx), leaf_digest(b, ctx)) {
        (Some(x), Some(y)) => x == y,
        _ => false,
    }
}

fn leaf_digest(d: &Download, ctx: &mut Ctx) -> Option<Vec<(String, String, String)>> {
    let (files, ..) = read_download(d).ok()?;
    let u = match ctx.unar.as_mut() {
        Some(x) => Unpacker::with_external(x).unpack_files(files),
        None => Unpacker::new().unpack_files(files),
    };
    if !u.unopened.is_empty() {
        return None;
    }
    let mut v: Vec<_> = u
        .leaves
        .iter()
        .filter(|l| l.path.rsplit('/').next() != Some(".DS_Store"))
        .map(|l| {
            (
                l.path.clone(),
                sha256_hex(&l.file.data),
                sha256_hex(&l.file.rsrc),
            )
        })
        .collect();
    v.sort();
    Some(v)
}

/// The saved index page's figures for an add-on.
fn info(a: &ambrosia::Entry) -> AmbrosiaInfo {
    AmbrosiaInfo {
        category: a.category.clone(),
        size: a.size.clone(),
        date: a.date.clone(),
        rating: a.rating,
        votes: a.votes,
        downloads: a.downloads,
    }
}

/// A plug-in in parts, by the index page's figures for its parts: their downloads and votes added
/// up, the rating weighted by votes, the latest date, and their sizes listed.
fn combined(ambs: &[Option<ambrosia::Entry>]) -> Option<AmbrosiaInfo> {
    let found: Vec<&ambrosia::Entry> = ambs.iter().flatten().collect();
    let first = found.first()?;
    let total = |f: fn(&ambrosia::Entry) -> Option<u32>| {
        let v: Vec<u32> = found.iter().filter_map(|a| f(a)).collect();
        (!v.is_empty()).then(|| v.iter().sum())
    };
    let (weighted, votes) = found
        .iter()
        .filter_map(|a| Some((a.rating?, a.votes?)))
        .fold((0.0, 0u32), |(s, n), (r, v)| (s + r * f64::from(v), n + v));
    Some(AmbrosiaInfo {
        category: first.category.clone(),
        size: found
            .iter()
            .map(|a| a.size.as_str())
            .collect::<Vec<_>>()
            .join(" + "),
        date: found
            .iter()
            .map(|a| a.date.clone())
            .max()
            .unwrap_or_default(),
        rating: (votes > 0).then(|| (weighted / f64::from(votes) * 100.0).round() / 100.0),
        votes: total(|a| a.votes),
        downloads: total(|a| a.downloads),
    })
}

// ---------------------------------------------------------------------------------------------
// Converting one download

struct Ctx {
    output: PathBuf,
    index: ambrosia::Index,
    /// The game's own resources, each type and ID's SHA-256.
    nova: Option<picture::Base>,
    unar: Option<unar::Unar>,
    used_names: HashSet<String>,
    /// The slugs given so far: a later item with the same one gets `-2`, `-3`...
    used_slugs: HashSet<String>,
}

struct Plug {
    /// Which of the download's parts it came from (0 for a download in one part).
    part: usize,
    path: String,
    resources: ResourceFile,
    /// The original `.rez` bytes, kept as they are; `None` for a converted fork or a repaired `.rez`.
    original: Option<Vec<u8>>,
    /// It was a Windows `.rez` (not a Mac resource fork).
    from_rez: bool,
    via: Vec<&'static str>,
}

#[derive(Default)]
struct Shape {
    rez: bool,
    appledouble: bool,
    nested: bool,
    lost: bool,
}

const MAC_WRAPPERS: [&str; 9] = [
    "binhex",
    "macbinary",
    "stuffit",
    "stuffit5",
    "stuffitx",
    "compactpro",
    "rar",
    "7z",
    "disk image",
];

fn convert(d: &Download, ctx: &mut Ctx) -> (Item, Vec<(String, Shape)>) {
    let joined = !d.parts.is_empty();
    let parts: Vec<&Download> = if joined {
        d.parts.iter().collect()
    } else {
        vec![d]
    };
    let ambs: Vec<Option<ambrosia::Entry>> = parts
        .iter()
        .map(|p| ctx.index.find(&p.file_name).cloned())
        .collect();
    let amb = ambs[0].clone();
    let id = ambrosia::number(&d.file_name);
    let out_stem = if joined {
        without_part(&stem(&d.file_name))
    } else {
        stem(&d.file_name)
    };
    let name = amb
        .as_ref()
        .map(|a| a.name.clone())
        .filter(|n| !n.is_empty())
        .unwrap_or_else(|| stem(&d.file_name));
    let mut item = Item {
        name: if joined { without_part(&name) } else { name },
        description: amb
            .as_ref()
            .map(|a| a.description.clone())
            .filter(|s| !s.is_empty()),
        author: ambs
            .iter()
            .flatten()
            .map(|a| a.author.clone())
            .find(|a| !a.is_empty() && a != "Anonymous"),
        category: d.category.clone(),
        game: GAME,
        ambrosia: if joined {
            combined(&ambs)
        } else {
            amb.as_ref().map(info)
        },
        notes: d.notes.clone(),
        ..Default::default()
    };
    item.id = match id {
        Some(n) => n.to_string(),
        None => {
            let base = slug(&item.name);
            let mut s = base.clone();
            let mut n = 2;
            while !ctx.used_slugs.insert(s.clone()) {
                s = format!("{base}-{n}");
                n += 1;
            }
            s
        }
    };

    let mut part_files = Vec::new();
    let mut part_read = Vec::new();
    for p in &parts {
        match read_download(p) {
            Ok((files, size, sha, kind, zipped)) => {
                part_files.push(files);
                part_read.push((size, sha, kind, zipped));
            }
            Err(e) => {
                item.status = "error";
                item.notes
                    .push(format!("can't read the download {}: {e}", p.file_name));
                return (item, Vec::new());
            }
        }
    }
    let kinds: Vec<String> = part_read.iter().map(|r| r.2.clone()).collect();
    let mut parts_out = Vec::new();
    let (size, sha, kind, zipped) = if joined {
        // The original: the parts' downloads, each as it is, in one zip.
        let mut entries = Vec::new();
        for (k, p) in parts.iter().enumerate() {
            let (size, sha, kind, _) = &part_read[k];
            parts_out.push(PartOut {
                ambrosia_id: ambrosia::number(&p.file_name),
                name: ambs[k]
                    .as_ref()
                    .map(|a| a.name.clone())
                    .filter(|n| !n.is_empty())
                    .unwrap_or_else(|| stem(&p.file_name)),
                file: p.file_name.clone(),
                size: *size,
                sha256: sha.clone(),
                kind: kind.clone(),
                ambrosia: ambs[k].as_ref().map(info),
            });
            let modified = std::fs::metadata(&p.path)
                .and_then(|m| m.modified())
                .unwrap_or(std::time::UNIX_EPOCH);
            let data = part_files[k]
                .first()
                .map(|(_, f)| f.data.clone())
                .unwrap_or_default();
            entries.push((p.file_name.clone(), data, modified));
        }
        match evn::write_stored_zip(&entries) {
            Ok(z) => (z.len() as u64, sha256_hex(&z), "parts".to_string(), Some(z)),
            Err(e) => {
                item.status = "error";
                item.notes
                    .push(format!("can't zip the parts' downloads: {e}"));
                return (item, Vec::new());
            }
        }
    } else {
        part_read.pop().unwrap()
    };
    item.source = ItemSource {
        ambrosia_id: id,
        file: if joined {
            format!("{out_stem}.zip")
        } else if zipped.is_some() {
            format!("{}.zip", d.file_name)
        } else {
            d.file_name.clone()
        },
        size,
        sha256: sha.clone(),
        path: None,
        zipped: zipped.is_some(),
        kind,
        holds: Vec::new(),
        parts: parts_out,
    };
    if zipped.is_some()
        && let Some((p, _)) = part_files
            .iter()
            .flatten()
            .find(|(_, f)| !f.rsrc.is_empty())
    {
        item.notes.push(format!(
            "{p}: its resource fork isn't in the zipped original"
        ));
    }
    if part_files
        .iter()
        .flatten()
        .all(|(_, f)| f.data.is_empty() && f.rsrc.is_empty())
    {
        item.status = "missing";
        item.notes.push("the download is empty (0 bytes)".into());
        return (item, Vec::new());
    }

    // Each part unpacked on its own; its files keep the part's number.
    let mut shapes: Vec<(String, Shape)> =
        kinds.into_iter().map(|k| (k, Shape::default())).collect();
    let mut leaves: Vec<(usize, Leaf)> = Vec::new();
    let mut unopened: Vec<Unopened> = Vec::new();
    let mut problems: Vec<String> = Vec::new();
    for (k, files) in part_files.into_iter().enumerate() {
        let u = match ctx.unar.as_mut() {
            Some(x) => Unpacker::with_external(x).unpack_files(files),
            None => Unpacker::new().unpack_files(files),
        };
        shapes[k].1.nested = !u.unopened.is_empty();
        problems.extend(u.problems);
        unopened.extend(u.unopened);
        leaves.extend(u.leaves.into_iter().map(|l| (k, l)));
    }
    item.notes.extend(problems.iter().cloned());
    for u in &unopened {
        item.unopened.push(UnopenedOut {
            path: u.path.clone(),
            kind: u.kind.label(),
            size: u.size,
            why: u.why.clone(),
        });
    }

    let mut plugs: Vec<Plug> = Vec::new();
    let (mut media, mut docs) = (Vec::new(), Vec::new());
    let (mut other_game, mut lost, mut broken, mut programs, mut stand_ins) =
        (Vec::new(), Vec::new(), Vec::new(), Vec::new(), Vec::new());
    // Whether the original holds anything worth offering: an archive left unopened, or any file
    // but an empty one or a stand-in. (A font, or a folder icon in an `Icon\r` file, is nothing
    // for the game but still something.)
    let mut holds = !unopened.is_empty();
    for (part, leaf) in leaves {
        let shape = &mut shapes[part].1;
        if leaf.via.iter().skip(1).any(|w| MAC_WRAPPERS.contains(w)) {
            shape.nested = true;
        }
        if leaf.via.contains(&"appledouble") && !leaf.file.rsrc.is_empty() {
            shape.appledouble = true;
        }
        let stand = stand_in(&leaf.file);
        let what = classify(&leaf.file);
        holds |= stand.is_none() && !(leaf.file.data.is_empty() && leaf.file.rsrc.is_empty());
        match what {
            What::Rez { resources, repairs } => {
                shape.rez = true;
                if resources.is_empty() {
                    item.notes
                        .push(format!("{}: a .rez with no resources; left out", leaf.path));
                } else {
                    // A .rez that needed repairs is written anew; any other is kept byte for byte.
                    let original = if repairs.is_empty() {
                        Some(leaf.file.data)
                    } else {
                        None
                    };
                    for r in &repairs {
                        item.notes.push(format!("{}: repaired: {r}", leaf.path));
                    }
                    plugs.push(Plug {
                        part,
                        path: leaf.path,
                        resources,
                        original,
                        from_rez: true,
                        via: leaf.via,
                    });
                }
            }
            What::NovaFork {
                mut resources,
                warning,
            } => {
                if let Some(w) = warning {
                    item.notes.push(format!("{}: {w}", leaf.path));
                }
                for c in rez::fit_names(&mut resources) {
                    item.notes.push(format!("{}: {c}", leaf.path));
                }
                if resources.is_empty() {
                    item.notes.push(format!(
                        "{}: a resource fork with no resources; left out",
                        leaf.path
                    ));
                } else {
                    plugs.push(Plug {
                        part,
                        path: leaf.path,
                        resources,
                        original: None,
                        from_rez: false,
                        via: leaf.via,
                    });
                }
            }
            What::OtherGame { why, .. } => other_game.push(format!("{}: {why}", leaf.path)),
            What::LostFork => {
                shape.lost = true;
                lost.push(format!(
                    "{}: {}",
                    leaf.path,
                    stand.unwrap_or_else(
                        || "0 bytes; a Mac file whose resource fork was lost".into()
                    )
                ))
            }
            What::Pilot => item.notes.push(format!(
                "{}: a Nova pilot (a saved game), not a plug-in",
                leaf.path
            )),
            What::Media { ext } => {
                let path = if leaf.path.to_lowercase().ends_with(ext) {
                    leaf.path
                } else {
                    format!("{}{ext}", leaf.path)
                };
                media.push((part, path, leaf.file.data));
            }
            What::Document => {
                if let Some(s) = stand {
                    stand_ins.push(format!("{}: {s}", leaf.path));
                }
                docs.push((part, leaf.path, leaf.file.data))
            }
            What::Program => programs.push(leaf.path),
            What::Junk => {}
            What::Broken(why) => broken.push(format!("{}: {why}", leaf.path)),
        }
    }
    if holds {
        let path = archive_path(&item.id, &item.source.sha256, &item.source.file);
        match &zipped {
            None => item.source.path = Some(path),
            Some(z) => {
                let out = ctx
                    .output
                    .join("originals")
                    .join(windows_safe(&d.category))
                    .join(&item.source.file);
                match std::fs::create_dir_all(out.parent().unwrap())
                    .and_then(|_| std::fs::write(&out, z))
                {
                    Ok(()) => item.source.path = Some(path),
                    Err(e) => item.notes.push(format!(
                        "can't write the zipped original {}: {e}",
                        out.display()
                    )),
                }
            }
        }
    }

    for p in &plugs {
        let mut ids = HashSet::new();
        let dups = p
            .resources
            .resources
            .iter()
            .filter(|r| !ids.insert((r.kind, r.id)))
            .count();
        if dups > 0 {
            item.notes.push(format!("{}: {dups} resources share a type and ID with another in the same file; kept as they are", p.path));
        }
    }
    // A download can hold the same plug-in twice (a Mac copy and a Windows one): keep one.
    plugs.sort_by_key(|p| !p.from_rez);
    let mut seen: HashMap<String, String> = HashMap::new();
    plugs.retain(|p| {
        let digest = p.resources.digest();
        if let Some(first) = seen.get(&digest) {
            item.notes.push(format!(
                "{}: the same resources as {first}; left out",
                p.path
            ));
            return false;
        }
        seen.insert(digest, p.path.clone());
        true
    });
    if plugs.iter().any(|p| p.from_rez) && plugs.iter().any(|p| !p.from_rez) {
        item.notes.push("holds both Windows .rez files and Mac plug-ins that differ; check they aren't two copies of one plug-in".into());
    }
    for x in &other_game {
        item.notes.push(format!(
            "{x}; not converted (EV and EV Override plug-ins are ported later)"
        ));
    }
    for x in &broken {
        item.notes.push(x.clone());
    }
    item.notes.extend(lost.iter().cloned());
    item.notes.extend(stand_ins.iter().cloned());
    // Some downloads are dozens of little patcher programs: name a few, not all of them.
    const LIST_PROGRAMS: usize = 5;
    if programs.len() > LIST_PROGRAMS + 1 {
        item.notes.push(format!(
            "{} programs left out, such as {}",
            programs.len(),
            programs[..LIST_PROGRAMS].join("; ")
        ));
    } else {
        for x in &programs {
            item.notes.push(format!("{x}: a program; left out"));
        }
    }

    if plugs.is_empty() && media.is_empty() {
        let needs_unar = unopened.iter().any(|u| u.needs_unar);
        item.status = if !other_game.is_empty() {
            "needs-port"
        } else if needs_unar {
            "needs-unar"
        } else if !unopened.is_empty() {
            "unsupported"
        } else if !lost.is_empty() || (!holds && !stand_ins.is_empty()) {
            "missing"
        } else if !broken.is_empty() || (!problems.is_empty() && docs.is_empty()) {
            "error"
        } else if item.source.kind == "other" && looks_like_archive_name(&d.file_name) {
            item.notes.push(format!(
                "named like an archive, but it's {} bytes of something else: a broken download",
                item.source.size
            ));
            "missing"
        } else {
            "not-a-plugin"
        };
        return (item, shapes);
    }
    // No file of ours for a utility, or for a guide without game data.
    let category = d.category.as_str();
    if AS_IS.contains(&category) {
        return (item, shapes);
    }
    if PAGES.contains(&category) {
        if !plugs.iter().any(|p| nova::has_data_types(&p.resources)) {
            return (item, shapes);
        }
        if !programs.is_empty() {
            item.notes.push("Nova game data beside a program: ours is offered, but check the data isn't the tool's own".into());
        }
    }
    if plugs.is_empty() {
        item.notes.push("movies or music only; no resources".into());
    }

    // Lay out the .evn: the .rez files in load order, then movies and music, then documents.
    let mut raw: Vec<(usize, String)> = Vec::new();
    for p in &plugs {
        let lower = p.path.to_lowercase();
        raw.push((
            p.part,
            if !p.from_rez && !lower.ends_with(".rez") {
                format!("{}.rez", p.path)
            } else {
                p.path.clone()
            },
        ));
    }
    raw.extend(media.iter().map(|(k, p, _)| (*k, p.clone())));
    raw.extend(docs.iter().map(|(k, p, _)| (*k, p.clone())));
    item.tc = raw
        .iter()
        .any(|(_, p)| p.split('/').any(|c| c.eq_ignore_ascii_case("Nova Files")));
    let paths = tidy_paths(&strip_each_part(&raw));
    let (rez_paths, rest) = paths.split_at(plugs.len());
    let (media_paths, doc_paths) = rest.split_at(media.len());

    let mut order: Vec<usize> = (0..plugs.len()).collect();
    order.sort_by_key(|&i| rez_paths[i].to_lowercase());
    let mut entries: Vec<EvnEntry> = Vec::new();
    for &i in &order {
        let data = plugs[i]
            .original
            .clone()
            .unwrap_or_else(|| rez::write(&plugs[i].resources));
        entries.push(EvnEntry {
            path: rez_paths[i].clone(),
            data,
        });
    }
    let mut m: Vec<(String, Vec<u8>)> = media_paths
        .iter()
        .cloned()
        .zip(media.into_iter().map(|(_, _, d)| d))
        .collect();
    m.sort_by_key(|(p, _)| p.to_lowercase());
    let mut dc: Vec<(String, Vec<u8>)> = doc_paths
        .iter()
        .cloned()
        .zip(docs.into_iter().map(|(_, _, d)| d))
        .collect();
    dc.sort_by_key(|(p, _)| p.to_lowercase());
    item.files = entries
        .iter()
        .map(|e| e.path.clone())
        .chain(m.iter().map(|(p, _)| p.clone()))
        .collect();
    entries.extend(m.into_iter().map(|(path, data)| EvnEntry { path, data }));
    entries.extend(dc.into_iter().map(|(path, data)| EvnEntry { path, data }));

    let from = if plugs.is_empty() {
        "media"
    } else if plugs.iter().any(|p| !p.from_rez) {
        "mac-resource-fork"
    } else {
        "rez"
    };
    let mut via: Vec<String> = Vec::new();
    for p in &plugs {
        for w in &p.via {
            if !via.iter().any(|v| v == w) {
                via.push(w.to_string());
            }
        }
    }
    let mut resources: BTreeMap<String, usize> = BTreeMap::new();
    let mut changes = Changes::default();
    for p in &plugs {
        for r in &p.resources.resources {
            *resources.entry(r.kind.text()).or_default() += 1;
            if let Some(nova) = &ctx.nova {
                let side = if nova.contains_key(&(r.kind, r.id)) {
                    &mut changes.replaced
                } else {
                    &mut changes.added
                };
                *side.entry(r.kind.text()).or_default() += 1;
            }
        }
    }
    item.resources = resources;
    if ctx.nova.is_some() {
        item.changes = Some(changes);
    }

    let plugin = PluginJson {
        format: evn::FORMAT,
        name: item.name.clone(),
        version: None,
        author: item.author.clone(),
        game: GAME.into(),
        game_min_version: None,
        category: d.category.clone(),
        tc: item.tc,
        files: item.files.clone(),
        source: Some(Source {
            ambrosia_id: id,
            file: item.source.file.clone(),
            sha256: sha,
        }),
        converted: Some(Converted {
            from: from.into(),
            by: BY.into(),
            status: "converted".into(),
            via: via.clone(),
        }),
    };
    let bytes = match evn::write(&plugin, &entries) {
        Ok(b) => b,
        Err(e) => {
            item.status = "error";
            item.notes.push(format!("writing the .evn failed: {e}"));
            return (item, shapes);
        }
    };
    // Read it back: every resource must be there, the same.
    if let Err(e) = verify(
        &bytes,
        &plugin,
        &order.iter().map(|&i| &plugs[i]).collect::<Vec<_>>(),
    ) {
        item.status = "error";
        item.notes
            .push(format!("the .evn didn't read back the same: {e}"));
        return (item, shapes);
    }

    let folder = windows_safe(&d.category);
    let mut name = format!("{out_stem}.evn");
    let mut n = 2;
    while !ctx
        .used_names
        .insert(format!("{folder}/{name}").to_lowercase())
    {
        name = format!("{out_stem} {n}.evn");
        n += 1;
    }
    let out_path = ctx.output.join(&folder).join(&name);
    if let Err(e) = std::fs::create_dir_all(out_path.parent().unwrap())
        .and_then(|_| std::fs::write(&out_path, &bytes))
    {
        item.status = "error";
        item.notes
            .push(format!("can't write {}: {e}", out_path.display()));
        return (item, shapes);
    }
    item.status = "converted";
    let sha = sha256_hex(&bytes);
    // Ours is offered, except for a TC played as its own game.
    match PLAYED_AS_GAMES.iter().find(|(id, _)| *id == item.id) {
        Some((_, game)) => {
            item.tc = true;
            item.notes.push(format!(
                "EVN-Native plays {game} as its own game, from the newer 1.1.6 build: only the original is offered"
            ));
        }
        None => item.path = Some(archive_path(&item.id, &sha, &name)),
    }
    item.file = Some(name);
    item.size = Some(bytes.len());
    item.sha256 = Some(sha);
    // Its picture: one of its own ships, picked by its download's SHA-256 (the files in the order
    // the game loads them).
    let loaded = order
        .iter()
        .flat_map(|&i| plugs[i].resources.resources.iter());
    if let Some(p) = picture::pick(loaded, ctx.nova.as_ref(), &item.source.sha256) {
        let png = p.image.png();
        let sha = sha256_hex(&png);
        let file = format!("{}.png", item.id);
        let at = ctx.output.join("pictures").join(&file);
        match std::fs::create_dir_all(at.parent().unwrap()).and_then(|_| std::fs::write(&at, &png))
        {
            Ok(()) => {
                item.picture = Some(PictureOut {
                    path: archive_path(&item.id, &sha, &file),
                    file,
                    width: p.image.width,
                    height: p.image.height,
                    size: png.len(),
                    sha256: sha,
                    of: p.of,
                    from: p.from,
                })
            }
            Err(e) => item
                .notes
                .push(format!("can't write {}: {e}", at.display())),
        }
    }
    item.converted = Some(ItemConverted {
        from: from.into(),
        by: BY,
        via,
    });
    (item, shapes)
}

/// A utility's status is `asis` and a guide's `page`, whatever was found in it, or `missing` when
/// its original holds nothing (no `source.path`) or was already found missing (lost forks, a broken
/// download). `error` and `needs-unar` stay: they're the converter's trouble, not the item's.
fn archive_status(item: &mut Item) {
    let kept = match item.category.as_str() {
        c if AS_IS.contains(&c) => "asis",
        c if PAGES.contains(&c) => "page",
        _ => return,
    };
    if matches!(item.status, "error" | "needs-unar" | "missing") {
        return;
    }
    item.status = if item.source.path.is_some() {
        kept
    } else {
        "missing"
    };
}

fn verify(bytes: &[u8], plugin: &PluginJson, plugs: &[&Plug]) -> Result<(), String> {
    let (back, entries) = evn::read(bytes).map_err(|e| e.to_string())?;
    if &back != plugin {
        return Err("plugin.json differs".into());
    }
    for f in &plugin.files {
        if !entries.iter().any(|e| &e.path == f) {
            return Err(format!("{f} is listed but missing"));
        }
    }
    let rez_entries: Vec<&EvnEntry> = entries.iter().filter(|e| rez::is_rez(&e.data)).collect();
    if rez_entries.len() < plugs.len() {
        return Err(format!(
            "{} .rez files written, {} read back",
            plugs.len(),
            rez_entries.len()
        ));
    }
    for (p, e) in plugs.iter().zip(rez_entries) {
        let rf = rez::read(&e.data).map_err(|err| format!("{}: {err}", e.path))?;
        p.resources
            .compare(&rf)
            .map_err(|err| format!("{}: {err}", e.path))?;
    }
    Ok(())
}

// ---------------------------------------------------------------------------------------------

fn load_nova_files(dir: &Path) -> std::io::Result<picture::Base> {
    let mut set = picture::Base::new();
    for e in std::fs::read_dir(dir)? {
        let p = e?.path();
        if p.extension().is_some_and(|x| x.eq_ignore_ascii_case("rez")) {
            let rf = rez::read(&std::fs::read(&p)?)
                .map_err(|e| std::io::Error::other(format!("{}: {e}", p.display())))?;
            set.extend(
                rf.resources
                    .iter()
                    .map(|r| ((r.kind, r.id), sha256_hex(&r.data))),
            );
        }
    }
    Ok(set)
}

fn explain(paths: &[PathBuf], unar: Option<PathBuf>, work: Option<&Path>) {
    // unar unpacks only where it's told to: no `--work`, no unar.
    let work = work.map(|w| w.join(".unar-explain"));
    let mut unar = match (unar, &work) {
        (Some(p), Some(w)) => Some(unar::Unar::new(p, w.clone())),
        (Some(_), None) => {
            eprintln!("unar: not used without --work <dir>; StuffIt and the like stay unopened");
            None
        }
        (None, _) => None,
    };
    for path in paths {
        let name = path
            .file_name()
            .map(|n| n.to_string_lossy().to_string())
            .unwrap_or_default();
        let d = Download::new(String::new(), path.clone(), name);
        let (files, size, sha, kind, _) = match read_download(&d) {
            Ok(x) => x,
            Err(e) => {
                println!("{}: {e}", path.display());
                continue;
            }
        };
        println!("{} ({kind}, {size} bytes, sha256 {sha})", path.display());
        let u = match unar.as_mut() {
            Some(x) => Unpacker::with_external(x).unpack_files(files),
            None => Unpacker::new().unpack_files(files),
        };
        for l in &u.leaves {
            let f = &l.file;
            let what = match classify(f) {
                What::Rez { resources, repairs } => format!(
                    "Windows .rez, {} resources{}",
                    resources.len(),
                    if repairs.is_empty() {
                        String::new()
                    } else {
                        format!("; repaired: {}", repairs.join("; "))
                    }
                ),
                What::NovaFork { resources, warning } => format!(
                    "Nova plug-in (fork), {} resources{}",
                    resources.len(),
                    warning.map(|w| format!("; {w}")).unwrap_or_default()
                ),
                What::OtherGame { resources, why, .. } => {
                    format!("other game ({why}), {} resources", resources.len())
                }
                What::LostFork => "lost fork".into(),
                What::Pilot => "pilot".into(),
                What::Media { ext } => format!("movie or music ({ext})"),
                What::Document => "document".into(),
                What::Program => "program".into(),
                What::Junk => "left out".into(),
                What::Broken(why) => format!("broken: {why}"),
            };
            let t = |o: Option<OsType>| o.map(|t| t.text()).unwrap_or_else(|| "-".into());
            println!(
                "  {}  [{}]  type {} creator {}  data {} rsrc {}  -> {what}",
                l.path,
                l.via.join(" > "),
                t(f.file_type),
                t(f.creator),
                f.data.len(),
                f.rsrc.len()
            );
            if matches!(classify(f), What::Document | What::Junk)
                && !f.rsrc.is_empty()
                && let Ok(rf) = evfiles::fork::read(&f.rsrc)
            {
                let types: Vec<String> = rf
                    .count_by_type()
                    .iter()
                    .map(|(k, v)| format!("{k}x{v}"))
                    .collect();
                println!("      fork: {}", types.join(" "));
            }
        }
        for x in &u.unopened {
            println!(
                "  unopened: {} ({}, {} bytes): {}",
                x.path,
                x.kind.label(),
                x.size,
                x.why
            );
        }
        for p in &u.problems {
            println!("  problem: {p}");
        }
    }
    if let Some(w) = &work {
        let _ = std::fs::remove_dir_all(w);
    }
}

fn main() {
    let args = parse_args();
    if !args.explain.is_empty() {
        let unar = if args.no_unar {
            None
        } else {
            args.unar.clone().or_else(unar::Unar::find)
        };
        return explain(&args.explain, unar, args.work.as_deref());
    }
    let index = match &args.index {
        Some(p) => {
            let html = std::fs::read(p).unwrap_or_else(|e| {
                eprintln!("can't read {}: {e}", p.display());
                std::process::exit(1)
            });
            let idx = ambrosia::Index::new(ambrosia::parse(&String::from_utf8_lossy(&html)));
            eprintln!("index: {} entries from {}", idx.len(), p.display());
            idx
        }
        None => ambrosia::Index::empty(),
    };
    let nova = args.nova_files.as_ref().map(|p| {
        load_nova_files(p).unwrap_or_else(|e| {
            eprintln!("can't read Nova Files: {e}");
            std::process::exit(1)
        })
    });
    if let Err(e) = std::fs::create_dir_all(&args.output) {
        eprintln!("can't create {}: {e}", args.output.display());
        std::process::exit(1);
    }
    let work = args.output.join(".unar-work");
    let unar = if args.no_unar {
        None
    } else {
        args.unar.clone().or_else(unar::Unar::find)
    };
    match &unar {
        Some(p) => eprintln!("unar: {}", p.display()),
        None => eprintln!(
            "unar: not found; StuffIt, Compact Pro, RAR and disk images are listed as needs-unar"
        ),
    }
    let mut ctx = Ctx {
        output: args.output.clone(),
        index,
        nova,
        unar: unar.map(|p| unar::Unar::new(p, work.clone())),
        used_names: HashSet::new(),
        used_slugs: HashSet::new(),
    };

    let downloads = list_downloads(&args.input).unwrap_or_else(|e| {
        eprintln!("can't list {}: {e}", args.input.display());
        std::process::exit(1)
    });
    let mut downloads = join_parts(downloads, &mut ctx);
    if let Some(only) = &args.only {
        downloads.retain(|d| {
            d.file_name.contains(only.as_str())
                || d.parts.iter().any(|p| p.file_name.contains(only.as_str()))
        });
    }

    let mut summary = Summary::default();
    let mut items = Vec::new();
    for (i, d) in downloads.iter().enumerate() {
        let (mut item, shapes) = convert(d, &mut ctx);
        archive_status(&mut item);
        let any = |f: fn(&Shape) -> bool| shapes.iter().any(|(_, s)| f(s));
        for (flag, word) in [
            (any(|s| s.rez), "rez"),
            (any(|s| s.appledouble), "appledouble"),
            (any(|s| s.nested), "nested-archive"),
            (any(|s| s.lost), "lost-fork"),
        ] {
            if flag {
                item.source.holds.push(word);
            }
        }
        eprintln!(
            "[{}/{}] {}/{}: {}",
            i + 1,
            downloads.len(),
            d.category,
            d.file_name,
            item.status
        );
        summary.items += 1;
        *summary.by_status.entry(item.status.into()).or_default() += 1;
        *summary
            .by_category
            .entry(d.category.clone())
            .or_default()
            .entry(item.status.into())
            .or_default() += 1;
        // Counted by download: each part of a plug-in in parts on its own.
        for (kind, shape) in &shapes {
            if kind == "zip" {
                let z = summary.zips.entry(d.category.clone()).or_default();
                z.zips += 1;
                z.with_rez += shape.rez as usize;
                z.with_appledouble_forks += shape.appledouble as usize;
                z.with_nested_mac_archives += shape.nested as usize;
                z.with_lost_forks += shape.lost as usize;
            }
        }
        items.push(item);
    }
    let _ = std::fs::remove_dir_all(&work);

    let index = Index {
        format: 1,
        game: GAME,
        converter: BY,
        summary,
        items,
    };
    let json = serde_json::to_string_pretty(&index).unwrap() + "\n";
    let index_path = args.output.join("index.json");
    if let Err(e) = std::fs::write(&index_path, json) {
        eprintln!("can't write {}: {e}", index_path.display());
        std::process::exit(1);
    }

    let s = &index.summary;
    println!("{} items -> {}", s.items, index_path.display());
    println!("by status:");
    for (k, v) in &s.by_status {
        println!("  {k:<14} {v:>5}");
    }
    println!("by category:");
    for (cat, m) in &s.by_category {
        let parts: Vec<String> = m.iter().map(|(k, v)| format!("{k} {v}")).collect();
        println!("  {cat:<10} {}", parts.join(", "));
    }
    println!("zips:");
    for (cat, z) in &s.zips {
        println!(
            "  {cat:<10} {} zips: {} with .rez, {} with AppleDouble forks, {} with nested Mac archives, {} with lost forks",
            z.zips,
            z.with_rez,
            z.with_appledouble_forks,
            z.with_nested_mac_archives,
            z.with_lost_forks
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names() {
        assert_eq!(stem("1558_Desc_Fixer.zip"), "1558_Desc_Fixer");
        assert_eq!(
            stem("1451_AdditiveColorTtab.bin.sit.hqx"),
            "1451_AdditiveColorTtab"
        );
        assert_eq!(
            stem("2087_StarWarsMap_1.0zip.zip"),
            "2087_StarWarsMap_1.0zip"
        );
        assert_eq!(windows_safe("Plug: The Sequel?. "), "Plug_ The Sequel_");
        assert_eq!(windows_safe("   .rez"), "   .rez"); // a plug-in named only spaces
        assert_eq!(windows_safe("  "), "_");
        let t = tidy_paths(&[
            "Arpia v1.1/Arpia.rez".into(),
            "Arpia v1.1/Read Me.txt".into(),
            "Arpia v1.1/read me.txt".into(),
        ]);
        assert_eq!(t, vec!["Arpia.rez", "Read Me.txt", "read me 2.txt"]);
        let t = tidy_paths(&["TC/Nova Files/a.rez".into(), "TC/Nova Files/b.rez".into()]);
        assert_eq!(t, vec!["Nova Files/a.rez", "Nova Files/b.rez"]);
    }

    #[test]
    fn addresses() {
        let sha = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";
        assert_eq!(
            archive_path("3396", sha, "3396_Indie Valk 2.evn"),
            "archive/evn/3396/9f86d081884c/3396_Indie_Valk_2.evn"
        );
        // One `_` for each character, however many bytes it takes.
        assert_eq!(url_safe("Dësc Fixer (1).sit.hqx"), "D_sc_Fixer__1_.sit.hqx");
        assert_eq!(url_safe("Shïp~Bits_v1-2.zip"), "Sh_p_Bits_v1-2.zip");
        assert_eq!(url_safe(".."), "_..");
    }

    #[test]
    fn parts() {
        let key = |s: &str| part_of(s).map(|(k, n)| format!("{k} #{n}"));
        assert_eq!(
            key("1475_Ashen_Galaxy_part_1.zip").unwrap(),
            "ashen galaxy #1"
        );
        assert_eq!(key("2131_Unity_Part1.sit.hqx").unwrap(), "unity #1");
        assert_eq!(key("2132_Unity_Part_2.sit.hqx").unwrap(), "unity #2");
        assert_eq!(key("Colosseum 1.2 Part 1").unwrap(), "colosseum 1.2 #1");
        assert_eq!(
            key("1536_Colosseum_1.2_Part_1.zip").unwrap(),
            "colosseum 1.2 #1"
        );
        assert_eq!(key("1300_Counterpart2.zip"), None);
        assert_eq!(key("1617_EVolutionTrailer.sitx"), None);
        assert_eq!(without_part("Unity Part1.sit"), "Unity");
        assert_eq!(without_part("Ashen Galaxy part 1"), "Ashen Galaxy");
        assert_eq!(
            without_part("1534_Colosseum_1.1_Part_1"),
            "1534_Colosseum_1.1"
        );
        let raw = [
            (0, "Colosseum 1.2 Part 1/CTC Base.rez".to_string()),
            (1, "Colosseum 1.2 Part 2/CTC Graphics.rez".to_string()),
            (1, "Colosseum 1.2 Part 2/Shots/Title.png".to_string()),
        ];
        assert_eq!(
            tidy_paths(&strip_each_part(&raw)),
            vec!["CTC Base.rez", "CTC Graphics.rez", "Shots/Title.png"]
        );
    }

    #[test]
    fn slugs() {
        assert_eq!(slug("Teacup TC"), "teacup-tc");
        assert_eq!(slug("Colosseum 1.2 Part 1"), "colosseum-1-2-part-1");
        assert_eq!(slug("  Dësc Fixer!! "), "d-sc-fixer");
        assert_eq!(slug("1891"), "item-1891");
        assert_eq!(slug("???"), "item");
    }

    #[test]
    fn utilities_and_guides_get_their_own_statuses() {
        let status = |category: &str, status: &'static str, offered: bool| {
            let mut item = Item {
                category: category.into(),
                status,
                source: ItemSource {
                    path: offered.then(|| "archive/evn/1/x/y".into()),
                    ..Default::default()
                },
                ..Default::default()
            };
            archive_status(&mut item);
            item.status
        };
        assert_eq!(status("Utilities", "not-a-plugin", true), "asis");
        assert_eq!(status("Utilities", "unsupported", true), "asis");
        assert_eq!(status("Utilities", "not-a-plugin", false), "missing");
        assert_eq!(status("Guides", "converted", true), "page");
        assert_eq!(status("Guides", "not-a-plugin", true), "page");
        assert_eq!(status("Guides", "missing", true), "missing");
        assert_eq!(status("Guides", "error", true), "error");
        assert_eq!(status("Plugins", "converted", true), "converted");
        assert_eq!(status("Misc", "not-a-plugin", true), "not-a-plugin");
    }
}
