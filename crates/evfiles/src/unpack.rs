//! Peels a download down to its files: zips (pairing each `._` AppleDouble file with its data
//! file), BinHex, MacBinary, AppleSingle and gzip, as deep as they nest. Archives this crate can't
//! open (StuffIt, Compact Pro...) go to an [`External`] opener if there is one, and are listed as
//! unopened if not.
//!
//! Nothing is written to disk and nothing is run.

use crate::resource::MacFile;
use crate::sniff::{Kind, sniff};
use crate::{Result, applefile, binhex, macbinary, macroman};
use std::collections::{HashMap, HashSet};
use std::io::{Cursor, Read};

/// A file at the bottom of the wrappers, with its path inside the download (`/`-separated) and the
/// wrappers it came out of, outermost first.
#[derive(Debug)]
pub struct Leaf {
    pub path: String,
    pub file: MacFile,
    pub via: Vec<&'static str>,
}

/// An archive that wasn't opened.
#[derive(Debug)]
pub struct Unopened {
    pub path: String,
    pub kind: Kind,
    pub size: usize,
    pub why: String,
    /// Left unopened only because no `unar` was there to open it (not because it failed).
    pub needs_unar: bool,
}

#[derive(Debug, Default)]
pub struct Unpacked {
    pub leaves: Vec<Leaf>,
    pub unopened: Vec<Unopened>,
    /// Damage found on the way: CRC mismatches, unreadable zip entries, broken wrappers.
    pub problems: Vec<String>,
}

/// Opens archives this crate can't, such as StuffIt (the batch converter runs `unar`).
pub trait External {
    /// The archive's files, with paths relative to the archive (`/`-separated), or `None` if it
    /// doesn't handle this kind.
    fn open(
        &mut self,
        kind: Kind,
        name: &str,
        data: &[u8],
    ) -> Result<Option<Vec<(String, MacFile)>>>;
}

pub struct Unpacker<'a> {
    external: Option<&'a mut dyn External>,
    pub max_depth: usize,
    /// The largest single file it will inflate, against zip bombs.
    pub max_size: u64,
}

impl Default for Unpacker<'_> {
    fn default() -> Self {
        Unpacker {
            external: None,
            max_depth: 12,
            max_size: 1 << 30,
        }
    }
}

pub fn join(dir: &str, name: &str) -> String {
    if dir.is_empty() {
        name.to_string()
    } else if name.is_empty() {
        dir.to_string()
    } else {
        format!("{dir}/{name}")
    }
}

fn split_parent(path: &str) -> (&str, &str) {
    match path.rfind('/') {
        Some(i) => (&path[..i], &path[i + 1..]),
        None => ("", path),
    }
}

/// A Mac file name as one path component: Mac names can hold `/`.
fn component(name: &str) -> String {
    name.replace('/', "-")
}

impl<'a> Unpacker<'a> {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn with_external(external: &'a mut dyn External) -> Self {
        Unpacker {
            external: Some(external),
            ..Self::default()
        }
    }

    /// Unpacks one downloaded file.
    pub fn unpack(&mut self, file: MacFile) -> Unpacked {
        let mut out = Unpacked::default();
        self.walk("", file, Vec::new(), 0, &mut out);
        out
    }

    /// Unpacks a folder's files, given with their paths inside it.
    pub fn unpack_files(&mut self, files: Vec<(String, MacFile)>) -> Unpacked {
        let mut out = Unpacked::default();
        for (path, f) in files {
            let (dir, _) = split_parent(&path);
            self.walk(dir, f, Vec::new(), 0, &mut out);
        }
        out
    }

    fn walk(
        &mut self,
        dir: &str,
        file: MacFile,
        via: Vec<&'static str>,
        depth: usize,
        out: &mut Unpacked,
    ) {
        let path = join(dir, &file.name);
        let leaf = |out: &mut Unpacked, file: MacFile, via: Vec<&'static str>| {
            out.leaves.push(Leaf {
                path: join(dir, &file.name),
                file,
                via,
            })
        };
        if file.data.is_empty() {
            return leaf(out, file, via);
        }
        if depth > self.max_depth {
            out.problems.push(format!(
                "{path}: wrapped more than {} deep; left as is",
                self.max_depth
            ));
            return leaf(out, file, via);
        }
        let with = |k: &'static str| {
            let mut v = via.clone();
            v.push(k);
            v
        };
        let unopened = |out: &mut Unpacked, kind: Kind, size: usize, why: String| {
            out.unopened.push(Unopened {
                path: path.clone(),
                kind,
                size,
                why,
                needs_unar: false,
            })
        };
        let mut kind = sniff(&file.name, &file.data);
        if kind == Kind::Other && file.name.to_ascii_lowercase().ends_with(".zip") {
            kind = Kind::Zip; // no zip header at the start: maybe a later part of a split zip
        }
        match kind {
            Kind::Zip => match read_zip(&file.data, self.max_size) {
                Ok(z) => {
                    out.problems
                        .extend(z.warnings.into_iter().map(|w| format!("{path}: {w}")));
                    for (p, size, why) in z.unreadable {
                        out.unopened.push(Unopened {
                            path: join(&path, &p),
                            kind: Kind::Zip,
                            size,
                            why,
                            needs_unar: false,
                        });
                    }
                    for e in z.files {
                        let (sub, _) = split_parent(&e.path);
                        let mut v = with("zip");
                        if let Some(side) = e.fork_from {
                            v.push(side);
                        }
                        self.walk(&join(dir, sub), e.file, v, depth + 1, out);
                    }
                }
                Err(e) => {
                    out.problems.push(format!("{path}: zip doesn't open: {e}"));
                    unopened(
                        out,
                        Kind::Zip,
                        file.data.len(),
                        format!("doesn't open as a zip ({e}); perhaps part of a split zip"),
                    );
                }
            },
            Kind::SplitZip => unopened(
                out,
                kind,
                file.data.len(),
                "the first part of a split zip; its other parts have to be joined to it".into(),
            ),
            Kind::StuffItSegment => unopened(
                out,
                kind,
                file.data.len(),
                "one segment of a split StuffIt archive; the segments have to be joined".into(),
            ),
            Kind::BinHex => match binhex::read(&file.data) {
                Ok((mut f, warnings)) => {
                    out.problems
                        .extend(warnings.into_iter().map(|w| format!("{path}: {w}")));
                    f.name = component(&f.name);
                    self.walk(dir, f, with("binhex"), depth + 1, out);
                }
                Err(e) => {
                    out.problems.push(format!("{path}: {e}"));
                    leaf(out, file, via);
                }
            },
            Kind::MacBinary => match macbinary::read(&file.data) {
                Ok(mut f) => {
                    f.name = component(&f.name);
                    self.walk(dir, f, with("macbinary"), depth + 1, out);
                }
                Err(e) => {
                    out.problems.push(format!("{path}: {e}"));
                    leaf(out, file, via);
                }
            },
            Kind::AppleSingle | Kind::AppleDouble => match applefile::read(&file.data) {
                Ok(af) => {
                    let name = af
                        .real_name
                        .clone()
                        .unwrap_or_else(|| file.name.trim_start_matches("._").to_string());
                    let mut f = MacFile::plain(component(&name), Vec::new());
                    af.apply_to(&mut f);
                    let label = if kind == Kind::AppleSingle {
                        "applesingle"
                    } else {
                        "appledouble"
                    };
                    self.walk(dir, f, with(label), depth + 1, out);
                }
                Err(e) => {
                    out.problems.push(format!("{path}: {e}"));
                    leaf(out, file, via);
                }
            },
            Kind::Gzip => {
                let mut inflated = Vec::new();
                let r = flate2::read::MultiGzDecoder::new(&file.data[..])
                    .take(self.max_size + 1)
                    .read_to_end(&mut inflated);
                match r {
                    Ok(_) if inflated.len() as u64 <= self.max_size => {
                        let lower = file.name.to_ascii_lowercase();
                        let name = if lower.ends_with(".gz") {
                            file.name[..file.name.len() - 3].to_string()
                        } else if lower.ends_with(".tgz") {
                            format!("{}.tar", &file.name[..file.name.len() - 4])
                        } else {
                            file.name.clone()
                        };
                        self.walk(
                            dir,
                            MacFile::plain(name, inflated),
                            with("gzip"),
                            depth + 1,
                            out,
                        );
                    }
                    Ok(_) => {
                        out.problems.push(format!(
                            "{path}: inflates past {} bytes; left as is",
                            self.max_size
                        ));
                        leaf(out, file, via);
                    }
                    Err(e) => {
                        out.problems.push(format!("{path}: gzip: {e}"));
                        leaf(out, file, via);
                    }
                }
            }
            k if k.needs_unar() => {
                let opened = match self.external.as_deref_mut() {
                    Some(ext) => ext.open(k, &file.name, &file.data),
                    None => Ok(None),
                };
                match opened {
                    Ok(Some(entries)) => {
                        for (rel, f) in entries {
                            let (sub, _) = split_parent(&rel);
                            self.walk(&join(dir, sub), f, with(k.label()), depth + 1, out);
                        }
                    }
                    Ok(None) => {
                        unopened(out, k, file.data.len(), "needs unar".into());
                        if let Some(u) = out.unopened.last_mut() {
                            u.needs_unar = true;
                        }
                    }
                    Err(e) => {
                        unopened(
                            out,
                            k,
                            file.data.len(),
                            format!("unar couldn't open it: {e}"),
                        );
                    }
                }
            }
            _ => leaf(out, file, via),
        }
    }
}

/// A zip entry's name: UTF-8 if it is, else Mac Roman (what Mac zip tools wrote before UTF-8).
fn decode_name(raw: &[u8]) -> String {
    match std::str::from_utf8(raw) {
        Ok(s) => s.to_string(),
        Err(_) => macroman::decode(raw),
    }
}

/// `/`-separated, with no empty, `.` or `..` parts.
fn clean_path(name: &str) -> String {
    name.replace('\\', "/")
        .split('/')
        .filter(|p| !p.is_empty() && *p != "." && *p != "..")
        .collect::<Vec<_>>()
        .join("/")
}

/// A file from a zip.
#[derive(Debug)]
pub struct ZipFile {
    /// The path in the zip.
    pub path: String,
    pub file: MacFile,
    /// Where its resource fork or Finder info came from, if from a file of its own: `appledouble`
    /// (macOS's `._name`) or `xtrastuf` (ZipIt's `XtraStuf.mac/name`, a bare resource fork).
    pub fork_from: Option<&'static str>,
}

#[derive(Debug, Default)]
pub struct Zip {
    pub files: Vec<ZipFile>,
    /// Entries that couldn't be read (encrypted, an unsupported method): path, size, why.
    pub unreadable: Vec<(String, usize, String)>,
    pub warnings: Vec<String>,
}

const XTRASTUF: &str = "XtraStuf.mac";

/// A zip's files, each `._` AppleDouble file and `XtraStuf.mac` fork merged into the file it
/// belongs to.
pub fn read_zip(data: &[u8], max_size: u64) -> Result<Zip> {
    let mut z = zip::ZipArchive::new(Cursor::new(data))?;
    let mut files: Vec<ZipFile> = Vec::new();
    let mut index: HashMap<String, usize> = HashMap::new();
    let mut doubles: Vec<(String, Vec<u8>)> = Vec::new();
    let mut xtra: Vec<(String, Vec<u8>)> = Vec::new();
    let mut folders: HashSet<String> = HashSet::new();
    let (mut warnings, mut unreadable) = (Vec::new(), Vec::new());
    for i in 0..z.len() {
        let (raw_name, raw_size) = match z.by_index_raw(i) {
            Ok(raw) => (
                clean_path(&decode_name(raw.name_raw())),
                raw.size() as usize,
            ),
            Err(err) => {
                unreadable.push((
                    format!("entry {i}"),
                    0,
                    format!("zip entry doesn't read: {err}"),
                ));
                continue;
            }
        };
        let mut e = match z.by_index(i) {
            Ok(e) => e,
            Err(err) => {
                unreadable.push((raw_name, raw_size, format!("zip entry doesn't read: {err}")));
                continue;
            }
        };
        let path = clean_path(&decode_name(e.name_raw()));
        if path.is_empty() {
            continue;
        }
        let mut p = path.as_str();
        while let Some(i) = p.rfind('/') {
            p = &p[..i];
            folders.insert(p.to_string());
        }
        if e.is_dir() {
            folders.insert(path);
            continue;
        }
        let mut buf = Vec::with_capacity(e.size().min(max_size) as usize);
        if let Err(err) = (&mut e).take(max_size + 1).read_to_end(&mut buf) {
            unreadable.push((
                path,
                e.size() as usize,
                format!("zip entry doesn't read: {err}"),
            ));
            continue;
        }
        if buf.len() as u64 > max_size {
            warnings.push(format!("{path}: over {max_size} bytes; skipped"));
            continue;
        }
        let (parent, base) = split_parent(&path);
        let macosx = path.starts_with("__MACOSX/");
        if base.starts_with("._") && applefile::is_apple_double(&buf) {
            let parent = if macosx {
                parent
                    .trim_start_matches("__MACOSX")
                    .trim_start_matches('/')
            } else {
                parent
            };
            doubles.push((join(parent, &base[2..]), buf));
            continue;
        }
        if macosx {
            continue; // other __MACOSX litter
        }
        if parent == XTRASTUF || parent.ends_with(&format!("/{XTRASTUF}")) {
            let owner = &parent[..parent.len() - XTRASTUF.len()];
            xtra.push((join(owner.trim_end_matches('/'), base), buf));
            continue;
        }
        index.insert(path.clone(), files.len());
        let file = MacFile::plain(base, buf);
        files.push(ZipFile {
            path,
            file,
            fork_from: None,
        });
    }
    for (key, ad) in doubles {
        let af = match applefile::read(&ad) {
            Ok(af) => af,
            Err(e) => {
                warnings.push(format!("{key}: AppleDouble doesn't read: {e}"));
                continue;
            }
        };
        if let Some(&i) = index.get(&key) {
            af.apply_to(&mut files[i].file);
            files[i].fork_from = Some("appledouble");
        } else if folders.contains(&key) {
            // A folder's Finder info.
        } else {
            let (_, base) = split_parent(&key);
            let mut f = MacFile::plain(base, Vec::new());
            af.apply_to(&mut f);
            index.insert(key.clone(), files.len());
            files.push(ZipFile {
                path: key,
                file: f,
                fork_from: Some("appledouble"),
            });
        }
    }
    for (key, fork) in xtra {
        match index.get(&key) {
            Some(&i) if files[i].file.rsrc.is_empty() => {
                files[i].file.rsrc = fork;
                files[i].fork_from = Some("xtrastuf");
            }
            Some(_) => warnings.push(format!(
                "{key}: a second resource fork in {XTRASTUF}; ignored"
            )),
            None => {
                let (_, base) = split_parent(&key);
                let f = MacFile {
                    name: base.to_string(),
                    rsrc: fork,
                    ..Default::default()
                };
                index.insert(key.clone(), files.len());
                files.push(ZipFile {
                    path: key,
                    file: f,
                    fork_from: Some("xtrastuf"),
                });
            }
        }
    }
    Ok(Zip {
        files,
        unreadable,
        warnings,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::resource::{OsType, Resource, ResourceFile};
    use std::io::Write;
    use zip::write::SimpleFileOptions;

    fn plugin_fork() -> Vec<u8> {
        let mut rf = ResourceFile::default();
        rf.resources.push(Resource::new(
            OsType::parse("shïp").unwrap(),
            128,
            "Ship",
            vec![0; 1860],
        ));
        crate::fork::write(&rf).unwrap()
    }

    fn zip_of(entries: &[(&str, Vec<u8>)]) -> Vec<u8> {
        let mut w = zip::ZipWriter::new(Cursor::new(Vec::new()));
        for (name, data) in entries {
            w.start_file(*name, SimpleFileOptions::default()).unwrap();
            w.write_all(data).unwrap();
        }
        w.finish().unwrap().into_inner()
    }

    #[test]
    fn mac_zip_pairs_appledouble() {
        let f = MacFile {
            name: "Plug".into(),
            file_type: OsType::parse("Npïf"),
            creator: OsType::parse("Növä"),
            data: vec![],
            rsrc: plugin_fork(),
        };
        let z = zip_of(&[
            ("Folder/Plug", vec![]),
            ("__MACOSX/Folder/._Plug", applefile::write_double(&f)),
            ("Folder/Read Me.txt", b"hi".to_vec()),
        ]);
        let u = Unpacker::new().unpack(MacFile::plain("1_Plug.zip", z));
        assert!(u.problems.is_empty(), "{:?}", u.problems);
        assert_eq!(u.leaves.len(), 2);
        let plug = u.leaves.iter().find(|l| l.path == "Folder/Plug").unwrap();
        assert_eq!(plug.file.rsrc, f.rsrc);
        assert_eq!(plug.file.file_type, f.file_type);
        assert_eq!(plug.via, vec!["zip", "appledouble"]);
    }

    #[test]
    fn zipit_xtrastuf_forks() {
        let fork = plugin_fork();
        let z = zip_of(&[
            ("XtraStuf.mac/sell escorts", fork.clone()),
            ("Docs/XtraStuf.mac/Plug", fork.clone()),
            ("Docs/Plug", vec![]),
        ]);
        let u = Unpacker::new().unpack(MacFile::plain("2006_sellescorts.zip", z));
        let mut paths: Vec<_> = u
            .leaves
            .iter()
            .map(|l| (l.path.as_str(), l.file.rsrc.len(), l.via.clone()))
            .collect();
        paths.sort();
        assert_eq!(
            paths,
            vec![
                ("Docs/Plug", fork.len(), vec!["zip", "xtrastuf"]),
                ("sell escorts", fork.len(), vec!["zip", "xtrastuf"])
            ]
        );
    }

    #[test]
    fn binhex_inside_zip_inside_macbinary() {
        let f = MacFile {
            name: "Inner".into(),
            rsrc: plugin_fork(),
            ..Default::default()
        };
        let hqx = binhex::write(&f);
        let z = zip_of(&[("Inner.hqx", hqx)]);
        let mb = macbinary::write(&MacFile::plain("Outer.zip", z));
        let u = Unpacker::new().unpack(MacFile::plain("9_Outer.zip.bin", mb));
        assert_eq!(u.leaves.len(), 1);
        assert_eq!(u.leaves[0].path, "Inner");
        assert_eq!(u.leaves[0].file.rsrc, f.rsrc);
        assert_eq!(u.leaves[0].via, vec!["macbinary", "zip", "binhex"]);
    }

    struct FakeUnar;
    impl External for FakeUnar {
        fn open(
            &mut self,
            kind: Kind,
            _: &str,
            _: &[u8],
        ) -> Result<Option<Vec<(String, MacFile)>>> {
            assert_eq!(kind, Kind::StuffIt5);
            Ok(Some(vec![(
                "Pack/A".into(),
                MacFile {
                    name: "A".into(),
                    rsrc: vec![1],
                    ..Default::default()
                },
            )]))
        }
    }

    #[test]
    fn stuffit_goes_to_the_external_opener() {
        let sit =
            b"StuffIt (c)1997-2002 Aladdin Systems, Inc., http://www.aladdinsys.com/StuffIt/\r\n"
                .to_vec();
        let u = Unpacker::new().unpack(MacFile::plain("x.sit", sit.clone()));
        assert_eq!(u.unopened.len(), 1);
        assert_eq!(u.unopened[0].kind, Kind::StuffIt5);
        let mut fake = FakeUnar;
        let u = Unpacker::with_external(&mut fake).unpack(MacFile::plain("x.sit", sit));
        assert!(u.unopened.is_empty());
        assert_eq!(u.leaves[0].path, "Pack/A");
        assert_eq!(u.leaves[0].via, vec!["stuffit5"]);
    }
}
