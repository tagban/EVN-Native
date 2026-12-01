//! Playing: the host the launcher ships (ev-host) runs the game module made for this computer against
//! the game's folder, in the edition the player picked. The launcher steps aside while it runs.

use std::fs;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

/// The host: on the Mac, in the app as an app of its own (Contents/Helpers/EV Nova Game.app, so the
/// game has its own name and icon in the Dock); on Windows and Linux, in the app's resources with
/// its SDL3 library (beside the launcher on Windows; /usr/lib/EV Nova on Linux); else the
/// repository's build/ (a development run: tools/build.py host).
pub fn host(resources: Option<&Path>) -> Option<PathBuf> {
    let name = if cfg!(windows) { "ev-host.exe" } else { "ev-host" };
    let mut candidates = Vec::new();
    if let Some(dir) = std::env::current_exe().ok().and_then(|e| e.parent().map(|p| p.to_path_buf())) {
        candidates.push(dir.join("../Helpers/EV Nova Game.app/Contents/MacOS").join(name));
        candidates.push(dir.join(name));
    }
    if let Some(r) = resources {
        candidates.push(r.join(name));
    }
    candidates.push(PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../build").join(name));
    candidates.into_iter().find(|p| p.is_file())
}

/// Starts the game; the caller waits on the child. Its output goes to <data>/logs/game.log.
pub fn start(data: &Path, resources: Option<&Path>, game: &Path, module: &Path, edition: &str) -> Result<std::process::Child, String> {
    let host = host(resources).ok_or("The game's host is missing from the launcher (EV Nova Game.app); reinstall EV Nova.")?;
    let logs = data.join("logs");
    fs::create_dir_all(&logs).map_err(|e| e.to_string())?;
    let log = fs::File::create(logs.join("game.log")).map_err(|e| e.to_string())?;
    let err = log.try_clone().map_err(|e| e.to_string())?;
    let user = data.join("evn-user");
    fs::create_dir_all(&user).map_err(|e| e.to_string())?;
    let mut c = Command::new(&host);
    crate::setup::no_console(&mut c);
    c.arg(game)
        .env("EVN_MODULE", module)
        .env("EVN_USER", &user)
        .env("EVN_EDITION", edition)
        .current_dir(data)
        .stdin(Stdio::null())
        .stdout(log)
        .stderr(err)
        .spawn()
        .map_err(|e| format!("Cannot start the game: {e}"))
}

/// The end of the game's log: why it stopped, when it stopped early.
pub fn log_tail(data: &Path, lines: usize) -> String {
    let t = fs::read_to_string(data.join("logs/game.log")).unwrap_or_default();
    let all: Vec<&str> = t.lines().collect();
    all[all.len().saturating_sub(lines)..].join("\n")
}
