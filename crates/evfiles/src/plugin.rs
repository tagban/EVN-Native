//! What each file in a download is: a Nova plug-in (Windows `.rez` or Mac resource fork), an EV or
//! EV Override plug-in, a Mac plug-in whose fork was lost, a movie or music file, a document, or
//! something to leave out.

use crate::nova;
use crate::resource::{MacFile, OsType, ResourceFile};
use crate::{fork, rez};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum Game {
    Nova,
    Override,
    Classic,
}

impl Game {
    pub fn name(self) -> &'static str {
        match self {
            Game::Nova => "EV Nova",
            Game::Override => "EV Override",
            Game::Classic => "Escape Velocity",
        }
    }

    /// The game a Mac file's Finder type says it's a plug-in for.
    pub fn from_finder_type(t: Option<OsType>) -> Option<Game> {
        let t = t?;
        [
            (nova::NOVA_PLUGIN, Game::Nova),
            (nova::OVERRIDE_PLUGIN, Game::Override),
            (nova::CLASSIC_PLUGIN, Game::Classic),
        ]
        .into_iter()
        .find(|(code, _)| OsType::parse(code) == Some(t))
        .map(|(_, g)| g)
    }
}

#[derive(Debug)]
pub enum What {
    /// A Windows Nova `.rez`, read, with anything that had to be repaired to read it
    /// ([`rez::read_repairing`]).
    Rez {
        resources: ResourceFile,
        repairs: Vec<String>,
    },
    /// A Mac Nova plug-in: its resource fork, read, with a warning if its records look odd.
    NovaFork {
        resources: ResourceFile,
        warning: Option<String>,
    },
    /// A Mac plug-in for another game, or with records in another layout: to be ported, later.
    OtherGame {
        resources: ResourceFile,
        game: Option<Game>,
        why: String,
    },
    /// A Mac file with neither fork: almost always a plug-in that lost its resource fork.
    LostFork,
    /// A Nova pilot (a saved game, Finder type `NpïL`), not a plug-in.
    Pilot,
    /// A movie or music file the game finds by name beside the `.rez` files, with the extension
    /// the game expects (`.mov` or `.mp3`), which the name may lack.
    Media { ext: &'static str },
    /// A readme, picture or other document: kept as the author wrote it.
    Document,
    /// An application or other program: left out.
    Program,
    /// Desktop leftovers (`.DS_Store`, `Icon\r`...): left out.
    Junk,
    /// Claims to be a plug-in but can't be read.
    Broken(String),
}

fn is_junk_name(name: &str) -> bool {
    let lower = name.to_ascii_lowercase();
    matches!(
        lower.as_str(),
        ".ds_store"
            | "icon\r"
            | "thumbs.db"
            | "desktop.ini"
            | "desktop db"
            | "desktop df"
            | ".localized"
    ) || lower.starts_with("._")
        || lower == "icon"
}

const PROGRAM_TYPES: [&str; 9] = [
    "APPL", "appl", "APPC", "APPD", "cdev", "INIT", "thng", "dfil", "FNDR",
];

fn is_program(f: &MacFile) -> bool {
    let d = &f.data;
    if d.starts_with(b"MZ") || d.starts_with(b"\x7fELF") || d.starts_with(b"Joy!peff") {
        return true;
    }
    if d.len() >= 4 {
        let m = u32::from_be_bytes(d[0..4].try_into().unwrap());
        if matches!(
            m,
            0xFEEDFACE | 0xFEEDFACF | 0xCEFAEDFE | 0xCFFAEDFE | 0xCAFEBABE
        ) {
            return true;
        }
    }
    f.file_type
        .is_some_and(|t| PROGRAM_TYPES.iter().any(|p| OsType::parse(p) == Some(t)))
}

/// Empty files with these extensions are just empty, not plug-ins that lost their fork.
const DOCUMENT_EXTENSIONS: [&str; 16] = [
    ".txt", ".rtf", ".doc", ".pdf", ".htm", ".html", ".xml", ".css", ".js", ".jpg", ".gif", ".png",
    ".md", ".log", ".ini", ".cfg",
];

fn is_pilot(f: &MacFile, rf: Option<&ResourceFile>) -> bool {
    let pilot = OsType::parse("NpïL").unwrap();
    f.file_type == Some(pilot)
        || rf.is_some_and(|rf| !rf.is_empty() && rf.resources.iter().all(|r| r.kind == pilot))
}

/// An MPEG Layer III frame header: a frame sync, then a version, layer, bit rate and sample rate
/// that aren't reserved. (A UTF-16 text's byte-order mark, `FF FE`, has a frame sync too.)
fn mp3_frame(d: &[u8]) -> bool {
    d.len() > 4
        && d[0] == 0xFF
        && d[1] & 0xE0 == 0xE0
        && (d[1] >> 3) & 3 != 1
        && (d[1] >> 1) & 3 == 1
        && d[2] >> 4 != 0xF
        && (d[2] >> 2) & 3 != 3
}

/// The data fork EV-Edit wrote into the plug-ins it made: its name, as a Pascal string. Found
/// alone, it's what's left of a plug-in that lost its resource fork.
const EV_EDIT_STUB: &[u8] = b"\x07EV-Edit";

/// What a file that only stands in for one says it is, when it holds nothing of its own: EV-Edit's
/// eight-byte data fork without its resource fork, or a saved web page that only sends you on to
/// the real download.
pub fn stand_in(f: &MacFile) -> Option<String> {
    if !f.rsrc.is_empty() {
        return None;
    }
    if f.data == EV_EDIT_STUB {
        return Some(
            "8 bytes reading \"EV-Edit\": EV-Edit's data fork, from a Mac file whose resource fork was lost"
                .into(),
        );
    }
    if f.data.len() >= 1024 {
        return None;
    }
    let text = String::from_utf8_lossy(&f.data);
    let lower = text.to_ascii_lowercase(); // the same byte offsets as `text`
    if !lower.trim_start().starts_with('<')
        || !lower.contains("http-equiv")
        || !lower.contains("refresh")
    {
        return None;
    }
    let url = lower
        .find("url=")
        .map(|at| {
            text[at + 4..]
                .split(|c: char| c == '"' || c == '\'' || c == '>' || c.is_whitespace())
                .next()
                .unwrap_or("")
        })
        .filter(|u| !u.is_empty());
    Some(match url {
        Some(u) => {
            format!("a saved web page that only sends you on to {u}; the download isn't here")
        }
        None => "a saved web page that only sends you elsewhere; the download isn't here".into(),
    })
}

/// `.mov` or `.mp3`, by name, Finder type or content (a Mac file often has no extension).
fn media_ext(f: &MacFile) -> Option<&'static str> {
    let lower = f.name.to_ascii_lowercase();
    let d = &f.data;
    let has_ext = lower.rsplit_once('.').is_some_and(|(_, e)| {
        (1..=4).contains(&e.len()) && e.chars().all(|c| c.is_ascii_alphanumeric())
    });
    if lower.ends_with(".mov") || f.file_type == Some(OsType(*b"MooV")) {
        return Some(".mov");
    }
    if lower.ends_with(".mp3")
        || f.file_type == Some(OsType(*b"MPG3"))
        || f.file_type == Some(OsType(*b"MP3 "))
    {
        return Some(".mp3");
    }
    if has_ext {
        return None;
    }
    if d.starts_with(b"ID3") || mp3_frame(d) {
        return Some(".mp3");
    }
    if d.len() >= 8
        && [
            b"moov", b"mdat", b"ftyp", b"wide", b"free", b"skip", b"pnot",
        ]
        .iter()
        .any(|m| &d[4..8] == *m)
    {
        return Some(".mov");
    }
    None
}

pub fn classify(f: &MacFile) -> What {
    if is_junk_name(&f.name) {
        return What::Junk;
    }
    if rez::is_rez(&f.data) {
        return match rez::read_repairing(&f.data) {
            Ok((resources, repairs)) => What::Rez { resources, repairs },
            Err(e) => What::Broken(format!(".rez doesn't read: {e}")),
        };
    }
    let game = Game::from_finder_type(f.file_type);
    if !f.rsrc.is_empty() {
        match fork::read(&f.rsrc) {
            Ok(rf) => {
                if is_pilot(f, Some(&rf)) {
                    return What::Pilot;
                }
                if is_program(f) && game.is_none() {
                    return What::Program;
                }
                match game {
                    Some(Game::Nova) => return nova_or_other(rf, true),
                    Some(g) => {
                        return What::OtherGame {
                            resources: rf,
                            game: Some(g),
                            why: format!("a plug-in for {}", g.name()),
                        };
                    }
                    None if nova::has_game_types(&rf) => return nova_or_other(rf, false),
                    // No Finder type and no data fork, but code: a program that lost its Finder
                    // info (an editor's add-on, an extension), not a plug-in.
                    None if f.data.is_empty() && nova::has_code(&rf) => return What::Program,
                    // No Finder type (lost on the way), no data fork, no code, and resources the
                    // game reads, such as a dialog or sounds: a plug-in.
                    None if f.data.is_empty() && nova::has_plugin_types(&rf) => {
                        let warning = Some(
                            "no Finder type; taken as a Nova plug-in by its resources".to_string(),
                        );
                        return What::NovaFork {
                            resources: rf,
                            warning,
                        };
                    }
                    None => {} // a readme's styles, an icon: the data fork is what matters
                }
            }
            Err(e) if game.is_some() => {
                return What::Broken(format!("resource fork doesn't read: {e}"));
            }
            Err(_) => {}
        }
    } else if f.data.is_empty() {
        let lower = f.name.to_ascii_lowercase();
        let base = lower.rsplit('/').next().unwrap_or(&lower);
        // An empty file named like a document, or a hidden one (an `.rtfd`'s
        // `.typeAttributes.dict`): just an empty file, not a lost fork.
        if is_pilot(f, None)
            || base.starts_with('.')
            || DOCUMENT_EXTENSIONS.iter().any(|e| lower.ends_with(e))
        {
            return What::Junk;
        }
        return What::LostFork;
    }
    if f.data.is_empty() {
        return What::Junk; // a fork with nothing for the game, and no data
    }
    if f.rsrc.is_empty() && f.data == EV_EDIT_STUB {
        return What::LostFork;
    }
    // A resource fork saved as an ordinary file (by a tool that copied the fork, not the file).
    if fork::looks_like_fork(&f.data)
        && let Ok(rf) = fork::read(&f.data)
    {
        if is_pilot(f, Some(&rf)) {
            return What::Pilot;
        }
        if game.is_some() || nova::has_game_types(&rf) {
            let mut as_fork = f.clone();
            as_fork.rsrc = std::mem::take(&mut as_fork.data);
            return match classify(&as_fork) {
                What::NovaFork { resources, warning } => {
                    let note = "a resource fork saved as a plain file";
                    let warning = Some(match warning {
                        Some(w) => format!("{note}; {w}"),
                        None => note.to_string(),
                    });
                    What::NovaFork { resources, warning }
                }
                other => other,
            };
        }
    }
    if is_program(f) {
        return What::Program;
    }
    if let Some(ext) = media_ext(f) {
        return What::Media { ext };
    }
    What::Document
}

/// A Nova plug-in's fork, unless most of its records aren't Nova's sizes.
fn nova_or_other(rf: ResourceFile, typed_nova: bool) -> What {
    let (good, total) = nova::layout_matches(&rf);
    if total > 0 && good * 2 < total {
        let why = format!(
            "{} of {total} records aren't Nova's sizes{}",
            total - good,
            if typed_nova {
                " (though its Finder type says Nova)"
            } else {
                "; probably EV or EV Override"
            }
        );
        if !typed_nova {
            return What::OtherGame {
                resources: rf,
                game: None,
                why,
            };
        }
        return What::NovaFork {
            resources: rf,
            warning: Some(why),
        };
    }
    What::NovaFork {
        resources: rf,
        warning: None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::resource::{OsType, Resource, ResourceFile};

    fn with_fork(name: &str, file_type: Option<&str>, types: &[&str]) -> MacFile {
        let mut rf = ResourceFile::default();
        for (i, t) in types.iter().enumerate() {
            let kind = OsType::parse(t).unwrap();
            rf.resources
                .push(Resource::new(kind, 128 + i as i16, "", vec![0; 4]));
        }
        MacFile {
            name: name.into(),
            file_type: file_type.and_then(OsType::parse),
            rsrc: fork::write(&rf).unwrap(),
            ..Default::default()
        }
    }

    #[test]
    fn empty_files() {
        let hidden = MacFile::plain("X.rtfd/.typeAttributes.dict", vec![]);
        assert!(matches!(classify(&hidden), What::Junk));
        let plug = MacFile::plain("Some Plug", vec![]);
        assert!(matches!(classify(&plug), What::LostFork));
    }

    #[test]
    fn stand_ins() {
        let stub = MacFile::plain("EV Helper", EV_EDIT_STUB.to_vec());
        assert!(matches!(classify(&stub), What::LostFork));
        assert!(stand_in(&stub).is_some());
        // With its resource fork, it's EV-Edit's plug-in, whole.
        let whole = MacFile {
            rsrc: vec![0; 256],
            ..stub.clone()
        };
        assert!(stand_in(&whole).is_none());
        let page = MacFile::plain(
            "1471_arpia.html",
            b"<META HTTP-EQUIV=\"Refresh\"\n      CONTENT=\"0; URL=http://www.example.be/download.php\">\n"
                .to_vec(),
        );
        assert_eq!(
            stand_in(&page).unwrap(),
            "a saved web page that only sends you on to http://www.example.be/download.php; the download isn't here"
        );
        let readme = MacFile::plain("Read Me.html", b"<html><body>Hello</body></html>".to_vec());
        assert!(stand_in(&readme).is_none());
    }

    #[test]
    fn utf16_text_isnt_music() {
        let strings = MacFile::plain("InfoPlist.strings", b"\xFF\xFE/\0*\0 \0".to_vec());
        assert!(matches!(classify(&strings), What::Document));
        let mp3 = MacFile::plain("Theme", b"\xFF\xFB\x90\x64\0\0\0\0".to_vec());
        assert!(matches!(classify(&mp3), What::Media { ext: ".mp3" }));
    }

    #[test]
    fn forks_without_a_finder_type() {
        // Dialogs and an editor's code (ResEdit's RSSC, a list LDEF): a program, not a plug-in.
        let tool = with_fork("NovaTools", None, &["DLOG", "DITL", "RSSC", "LDEF"]);
        assert!(matches!(classify(&tool), What::Program));
        // Dialogs only: taken as a plug-in, with a warning.
        let plug = with_fork("Interface", None, &["DLOG", "DITL"]);
        assert!(matches!(
            classify(&plug),
            What::NovaFork {
                warning: Some(_),
                ..
            }
        ));
        let app = with_fork("Patch", Some("APPL"), &["CODE", "DLOG"]);
        assert!(matches!(classify(&app), What::Program));
    }
}
