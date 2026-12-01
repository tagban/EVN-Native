//! StuffIt, Compact Pro, RAR and the like, opened with The Unarchiver's `unar` (LGPL), run as a
//! separate program. Each archive is written to a fresh folder under the work folder, unpacked there
//! with resource forks as `._` AppleDouble files, read back, and the folder removed. Nothing that
//! comes out of an archive is ever run.

use evfiles::applefile;
use evfiles::sniff::Kind;
use evfiles::unpack::External;
use evfiles::{Error, MacFile, Result};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

pub struct Unar {
    exe: PathBuf,
    work: PathBuf,
    count: usize,
}

impl Unar {
    /// `unar` on the PATH, or where Homebrew puts it.
    pub fn find() -> Option<PathBuf> {
        let mut dirs: Vec<PathBuf> = std::env::var_os("PATH")
            .map(|p| std::env::split_paths(&p).collect())
            .unwrap_or_default();
        dirs.push("/opt/homebrew/bin".into());
        dirs.push("/usr/local/bin".into());
        dirs.into_iter()
            .map(|d| d.join("unar"))
            .find(|p| p.is_file())
    }

    pub fn new(exe: PathBuf, work: PathBuf) -> Unar {
        Unar {
            exe,
            work,
            count: 0,
        }
    }
}

fn safe_name(name: &str) -> String {
    let s: String = name
        .chars()
        .map(|c| {
            if c == '/' || c == ':' || c.is_control() {
                '_'
            } else {
                c
            }
        })
        .collect();
    let s = s.trim_start_matches('.').trim().to_string();
    if s.is_empty() { "archive".into() } else { s }
}

impl External for Unar {
    fn open(
        &mut self,
        kind: Kind,
        name: &str,
        data: &[u8],
    ) -> Result<Option<Vec<(String, MacFile)>>> {
        if !kind.needs_unar() {
            return Ok(None);
        }
        self.count += 1;
        let dir = self.work.join(format!("{:06}", self.count));
        let _ = std::fs::remove_dir_all(&dir);
        let (inp, out) = (dir.join("in"), dir.join("out"));
        std::fs::create_dir_all(&inp)?;
        std::fs::create_dir_all(&out)?;
        let archive = inp.join(safe_name(name));
        std::fs::write(&archive, data)?;
        let run = Command::new(&self.exe)
            .args([
                "-quiet",
                "-no-recursion",
                "-no-directory",
                "-forks",
                "hidden",
                "-output-directory",
            ])
            .arg(&out)
            .arg(&archive)
            .current_dir(&dir)
            .stdin(Stdio::null())
            .output();
        let result = match run {
            Ok(o) if o.status.success() => read_tree(&out),
            Ok(o) => Err(Error::Format(format!(
                "unar exited with {}: {}",
                o.status,
                String::from_utf8_lossy(&o.stderr)
                    .lines()
                    .chain(String::from_utf8_lossy(&o.stdout).lines())
                    .collect::<Vec<_>>()
                    .join(" / ")
            ))),
            Err(e) => Err(Error::Io(e)),
        };
        let _ = std::fs::remove_dir_all(&dir);
        result.map(Some)
    }
}

/// A folder's files, with `._` AppleDouble files merged into their companions.
pub fn read_tree(root: &Path) -> Result<Vec<(String, MacFile)>> {
    let mut files: Vec<(String, MacFile)> = Vec::new();
    let mut doubles: Vec<(String, Vec<u8>)> = Vec::new();
    let mut stack = vec![(root.to_path_buf(), String::new())];
    while let Some((dir, rel)) = stack.pop() {
        let mut entries: Vec<_> = std::fs::read_dir(&dir)?.collect::<std::io::Result<_>>()?;
        entries.sort_by_key(|e| e.file_name());
        for e in entries {
            let name = e.file_name().to_string_lossy().to_string();
            let path = if rel.is_empty() {
                name.clone()
            } else {
                format!("{rel}/{name}")
            };
            let ft = e.file_type()?;
            if ft.is_symlink() {
                continue;
            }
            if ft.is_dir() {
                stack.push((e.path(), path));
                continue;
            }
            let data = std::fs::read(e.path())?;
            if let Some(base) = name.strip_prefix("._")
                && applefile::is_apple_double(&data)
            {
                let key = if rel.is_empty() {
                    base.to_string()
                } else {
                    format!("{rel}/{base}")
                };
                doubles.push((key, data));
                continue;
            }
            files.push((path, MacFile::plain(name, data)));
        }
    }
    for (key, ad) in doubles {
        let af = applefile::read(&ad)?;
        match files.iter_mut().find(|(p, _)| *p == key) {
            Some((_, f)) => af.apply_to(f),
            None => {
                let base = key.rsplit('/').next().unwrap_or(&key).to_string();
                let mut f = MacFile::plain(base, Vec::new());
                af.apply_to(&mut f);
                if !f.rsrc.is_empty() {
                    files.push((key, f));
                }
            }
        }
    }
    files.sort_by(|a, b| a.0.cmp(&b.0));
    Ok(files)
}
