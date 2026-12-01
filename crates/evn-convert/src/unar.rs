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
            Ok(o) => {
                let (stdout, stderr) = (
                    String::from_utf8_lossy(&o.stdout),
                    String::from_utf8_lossy(&o.stderr),
                );
                match read_tree(&out) {
                    // unar can say it succeeded and leave nothing ("No files extracted.").
                    Ok(files) if o.status.success() && files.is_empty() => {
                        Err(Error::Format(failure(o.status.code(), &stdout, &stderr)))
                    }
                    Ok(files) if o.status.success() => Ok(files),
                    Err(e) if o.status.success() => Err(e),
                    _ => Err(Error::Format(failure(o.status.code(), &stdout, &stderr))),
                }
            }
            Err(e) => Err(Error::Io(e)),
        };
        let _ = std::fs::remove_dir_all(&dir);
        result.map(Some)
    }
}

/// Why unar failed, from what it printed: its own messages ("Archive parsing failed!", "Failed!
/// (Wrong checksum)"), without its debug lines (which carry a time and process ID) or the line
/// naming the work folder, so the same archive always gives the same words.
fn failure(code: Option<i32>, stdout: &str, stderr: &str) -> String {
    let lines: Vec<&str> = stdout
        .lines()
        .chain(stderr.lines())
        .map(str::trim)
        .filter(|l| !l.is_empty() && !l.starts_with("Extraction to directory") && !is_nslog(l))
        .collect();
    let status = match code {
        Some(0) => "no files came out".to_string(),
        Some(c) => format!("unar exited with status {c}"),
        None => "unar was stopped".to_string(),
    };
    if lines.is_empty() {
        status
    } else {
        format!("{}; {status}", lines.join(" / "))
    }
}

/// An NSLog line: `2026-11-30 23:22:25.644 unar[32708:20893105] ...`.
fn is_nslog(line: &str) -> bool {
    let b = line.as_bytes();
    b.len() > 24
        && b[..4].iter().all(u8::is_ascii_digit)
        && b[4] == b'-'
        && b[..40.min(b.len())].windows(6).any(|w| w == b" unar[")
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

#[cfg(test)]
mod tests {
    use super::*;
    use evfiles::OsType;

    /// What `unar -forks hidden` leaves: each file's fork and Finder info in a `._` file beside it.
    #[test]
    fn read_tree_pairs_hidden_appledouble_files() {
        let root = std::env::temp_dir().join(format!("evn-convert-test-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("Pack")).unwrap();
        let plug = MacFile {
            name: "Plug".into(),
            file_type: OsType::parse("Npïf"),
            creator: OsType::parse("Növä"),
            data: vec![],
            rsrc: vec![1, 2, 3],
        };
        std::fs::write(root.join("Pack/Plug"), b"").unwrap();
        std::fs::write(root.join("Pack/._Plug"), applefile::write_double(&plug)).unwrap();
        std::fs::write(root.join("Read Me"), b"hello").unwrap();
        let files = read_tree(&root).unwrap();
        let _ = std::fs::remove_dir_all(&root);
        assert_eq!(files.len(), 2, "{files:?}");
        assert_eq!(files[0].0, "Pack/Plug");
        assert_eq!(files[0].1.rsrc, vec![1, 2, 3]);
        assert_eq!(files[0].1.file_type, OsType::parse("Npïf"));
        assert_eq!(files[1].0, "Read Me");
        assert_eq!(safe_name("../x:y"), "_x_y");
    }

    #[test]
    fn failures_read_the_same_every_time() {
        let err = "2026-11-30 23:27:38.872 unar[34812:20893105] 10: Star Wa\n2026-11-30 23:27:38.872 unar[34812:20893105] unknown tag 13\n";
        let out = "Archive parsing failed! (File is not fully supported.)\n";
        assert_eq!(
            failure(Some(1), out, err),
            "Archive parsing failed! (File is not fully supported.); unar exited with status 1"
        );
        let out = "  Mark V v1.0b/Mark V  (1327323 B, rsrc)... Failed! (Wrong checksum)\nExtraction to directory \"/x/000001/out\" failed (1 file failed.)\n";
        assert_eq!(
            failure(Some(1), out, ""),
            "Mark V v1.0b/Mark V  (1327323 B, rsrc)... Failed! (Wrong checksum); unar exited with status 1"
        );
        assert_eq!(failure(Some(2), "", ""), "unar exited with status 2");
        assert_eq!(failure(Some(0), "", ""), "no files came out");
    }
}
