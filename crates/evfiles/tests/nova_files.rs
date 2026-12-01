//! Reads every `.rez` in EV Nova CE's own `Nova Files` and writes it back: every resource must come
//! back the same, and the bytes too. Then the same resources go through a Mac resource fork and back.
//!
//! The game's files aren't in the repository. The test reads them from `EVN_NOVA_FILES`, or from
//! the project's usual place, and is skipped (with a message) when neither exists.

use evfiles::{fork, rez};
use std::path::PathBuf;

const DEFAULT: &str = "/Volumes/LargeApps/EV_2026/inputs/ce-full/extracted/EV Nova/Nova Files";

fn nova_files() -> Option<PathBuf> {
    let p = PathBuf::from(std::env::var("EVN_NOVA_FILES").unwrap_or_else(|_| DEFAULT.into()));
    p.is_dir().then_some(p)
}

#[test]
fn every_rez_in_nova_files_round_trips() {
    let Some(dir) = nova_files() else {
        eprintln!("skipped: no Nova Files at {DEFAULT} (set EVN_NOVA_FILES)");
        return;
    };
    let mut names: Vec<_> = std::fs::read_dir(&dir)
        .unwrap()
        .map(|e| e.unwrap().path())
        .filter(|p| p.extension().is_some_and(|x| x.eq_ignore_ascii_case("rez")))
        .collect();
    names.sort();
    assert!(!names.is_empty(), "no .rez files in {}", dir.display());

    let (mut files, mut resources) = (0, 0);
    for path in names {
        let name = path.file_name().unwrap().to_string_lossy().to_string();
        let original = std::fs::read(&path).unwrap();
        let rf = rez::read(&original).unwrap_or_else(|e| panic!("{name}: {e}"));
        assert!(!rf.is_empty(), "{name}: no resources");

        let written = rez::write(&rf);
        let back = rez::read(&written).unwrap();
        rf.compare(&back).unwrap_or_else(|e| panic!("{name}: {e}"));
        assert!(
            written == original,
            "{name}: resources match, but the bytes differ"
        );

        // A Mac resource fork holds up to 16 MB of data; Nova's own files are all under that.
        let forked = fork::read(&fork::write(&rf).unwrap()).unwrap();
        rf.compare(&forked)
            .unwrap_or_else(|e| panic!("{name} through a fork: {e}"));
        assert_eq!(
            rez::write(&forked),
            original,
            "{name}: through a fork, the bytes differ"
        );

        files += 1;
        resources += rf.len();
    }
    eprintln!("{files} files, {resources} resources: all round-trip, byte for byte");
    assert_eq!(files, 21, "CE r4 has 21 .rez files in Nova Files");
}
