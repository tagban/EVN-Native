//! Making the game: identify the EV Nova.exe the player has, translate it to C and compile that into
//! the game module (runtime/xi_game.h) the host loads.
//!
//! The game is the exe's own code translated, so it can't ship with the launcher. The launcher ships
//! the host (ev-host, prebuilt: the runtime, the Windows stand-ins, SDL3) and makes the rest here,
//! once per build of the exe: the translation (xi_recomp, in process) compiled by a C compiler, clang
//! if the computer has one, else zig, which the launcher downloads. The work is done in <data>/work
//! and only the module is kept, in <data>/games/<build>/. As in ffxi-native's launcher.

use serde::Serialize;
use sha2::{Digest, Sha256};
use std::ffi::OsString;
use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;

/// The engine's parts the build needs, relative to its root: copied to the work folder, and hashed
/// to tell a game made by an older launcher.
const ENGINE_PARTS: &[&str] = &[
    "meta",
    "runtime/guest.h",
    "runtime/runtime.h",
    "runtime/sse.h",
    "runtime/xi_game.h",
    "runtime/xi_module.c",
];

pub const MODULE_NAME: &str = if cfg!(target_os = "macos") {
    "ev_game.dylib"
} else if cfg!(windows) {
    "ev_game.dll"
} else {
    "ev_game.so"
};

/// What making the game needs from its surroundings: the launcher's window, or a terminal
/// (--make-game, main.rs).
pub trait Env: Sync {
    fn data_dir(&self) -> Result<PathBuf, String>;
    fn engine_dir(&self) -> PathBuf;
    fn progress(&self, fraction: f64, step: String);
    fn log(&self, line: &str);
}

/// The repository the launcher was built from: the engine for a development run.
pub fn repo_engine() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..")
}

fn skip(name: &str) -> bool {
    name == ".DS_Store" || name.starts_with("._")
}

fn files_under(root: &Path, rel: &Path, out: &mut Vec<PathBuf>) {
    let full = root.join(rel);
    if full.is_file() {
        out.push(rel.to_path_buf());
        return;
    }
    let Ok(rd) = fs::read_dir(&full) else { return };
    let mut names: Vec<_> = rd.filter_map(|e| e.ok()).map(|e| e.file_name()).collect();
    names.sort();
    for n in names {
        if !skip(&n.to_string_lossy()) {
            files_under(root, &rel.join(n), out);
        }
    }
}

fn engine_files(engine: &Path) -> Vec<PathBuf> {
    let mut out = Vec::new();
    for part in ENGINE_PARTS {
        files_under(engine, Path::new(part), &mut out);
    }
    out
}

/// A hash of the engine sources: a game made from other sources is outdated.
pub fn engine_hash(engine: &Path) -> String {
    let mut h = Sha256::new();
    for rel in engine_files(engine) {
        h.update(rel.to_string_lossy().replace('\\', "/").as_bytes());
        h.update([0]);
        if let Ok(bytes) = fs::read(engine.join(&rel)) {
            h.update(&bytes);
        }
    }
    hex(&h.finalize())[..16].to_string()
}

pub fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

pub fn sha256_file(path: &Path) -> Result<String, String> {
    let mut f = fs::File::open(path).map_err(|e| format!("Cannot read {}: {e}", path.display()))?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 16];
    loop {
        let n = f.read(&mut buf).map_err(|e| format!("Cannot read {}: {e}", path.display()))?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(hex(&h.finalize()))
}

// --- the game folder -----------------------------------------------------------------------------

/// A build of EV Nova.exe the launcher knows (meta/builds.json).
#[derive(Serialize, Clone, Debug)]
pub struct GameBuild {
    pub label: String,
    pub name: String,
    pub sha256: String,
    pub meta: String,
    pub patches: String,
    pub hooks: Vec<String>,
}

/// The EV Nova folder at or under what the player chose (they may pick the folder above it), as a
/// full path (the terminal's --make-game may be given a relative one; the config keeps it).
pub fn normalize_game_folder(chosen: &Path) -> Option<PathBuf> {
    let mut cands = vec![chosen.to_path_buf(), chosen.join("EV Nova")];
    if let Ok(rd) = fs::read_dir(chosen) {
        let mut subs: Vec<PathBuf> = rd.flatten().map(|e| e.path()).filter(|p| p.is_dir()).collect();
        subs.sort();
        cands.extend(subs);
    }
    cands.into_iter().find(|d| d.join("EV Nova.exe").is_file()).map(|d| fs::canonicalize(&d).unwrap_or(d))
}

/// Which build the folder's EV Nova.exe is.
pub fn identify(engine: &Path, game: &Path) -> Result<GameBuild, String> {
    let exe = game.join("EV Nova.exe");
    if !exe.is_file() {
        return Err(format!("There's no EV Nova.exe in {}.", game.display()));
    }
    let sha = sha256_file(&exe)?;
    let list: serde_json::Value = serde_json::from_str(&fs::read_to_string(engine.join("meta/builds.json")).map_err(|e| format!("meta/builds.json: {e}"))?)
        .map_err(|e| format!("meta/builds.json: {e}"))?;
    for b in list["builds"].as_array().into_iter().flatten() {
        if b["sha256"].as_str() == Some(sha.as_str()) {
            return Ok(GameBuild {
                label: b["label"].as_str().unwrap_or_default().to_string(),
                name: b["name"].as_str().unwrap_or_default().to_string(),
                sha256: sha,
                meta: b["meta"].as_str().unwrap_or_default().to_string(),
                patches: b["patches"].as_str().unwrap_or_default().to_string(),
                hooks: b["hooks"].as_array().into_iter().flatten().filter_map(|h| h.as_str().map(str::to_string)).collect(),
            });
        }
    }
    Err("This EV Nova.exe isn't a version the launcher knows yet. It plays EV Nova Community Edition r4 \
         (escape-velocity.games); a launcher update adds new ones."
        .into())
}

/// The game made for a build, if it's there and made by this engine: (module, outdated).
pub fn made_game(app: &dyn Env, label: &str) -> Option<(PathBuf, bool)> {
    let dir = app.data_dir().ok()?.join("games").join(label);
    let module = dir.join(MODULE_NAME);
    if !module.is_file() {
        return None;
    }
    let made_with = fs::read_to_string(dir.join("engine.txt")).unwrap_or_default();
    Some((module, made_with.trim() != engine_hash(&app.engine_dir())))
}

// --- the compiler --------------------------------------------------------------------------------

/// PATH for the tools the build runs: started from Finder or the Dock, an app's PATH has none of
/// Homebrew's folders.
fn tool_path() -> OsString {
    let mut dirs: Vec<PathBuf> = std::env::var_os("PATH").map(|p| std::env::split_paths(&p).collect()).unwrap_or_default();
    let extras: &[&str] = if cfg!(unix) { &["/opt/homebrew/bin", "/usr/local/bin", "/usr/bin", "/bin"] } else { &[] };
    for extra in extras {
        let p = PathBuf::from(extra);
        if !dirs.contains(&p) {
            dirs.push(p);
        }
    }
    std::env::join_paths(dirs).unwrap_or_default()
}

pub fn command(program: impl AsRef<std::ffi::OsStr>) -> Command {
    let mut c = Command::new(program);
    c.env("PATH", tool_path());
    no_console(&mut c);
    c
}

/// On Windows, a console program the launcher starts (the compiler, the game's host) opens no
/// console window of its own; its output still goes where the launcher sends it.
pub fn no_console(c: &mut Command) {
    #[cfg(windows)]
    std::os::windows::process::CommandExt::creation_flags(c, 0x0800_0000); // CREATE_NO_WINDOW
    #[cfg(not(windows))]
    let _ = c;
}

/// Opens a folder in the computer's file manager (Finder, Explorer, the desktop's), or a web page
/// in its browser.
pub fn open_on_desktop(what: impl AsRef<std::ffi::OsStr>) -> Result<(), String> {
    let what = what.as_ref();
    let mut c = if cfg!(target_os = "macos") {
        command("open")
    } else if cfg!(windows) {
        let web = what.to_str().is_some_and(|s| s.starts_with("https://"));
        if web {
            let mut c = command("rundll32.exe");
            c.arg("url.dll,FileProtocolHandler");
            c
        } else {
            command("explorer.exe")
        }
    } else {
        command("xdg-open")
    };
    c.arg(what).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
    c.spawn().map(|_| ()).map_err(|e| e.to_string())
}

fn output(program: impl AsRef<std::ffi::OsStr>, args: &[&str]) -> Option<String> {
    let o = command(program).args(args).stdin(Stdio::null()).stderr(Stdio::null()).output().ok()?;
    o.status.success().then(|| String::from_utf8_lossy(&o.stdout).trim().to_string())
}

/// The zig the launcher downloads when the computer has no C compiler: pinned, checked against the
/// SHA-256 ziglang.org publishes for it.
const ZIG_VERSION: &str = "0.16.0";

fn zig_target() -> &'static str {
    match (std::env::consts::ARCH, std::env::consts::OS) {
        ("aarch64", "macos") => "aarch64-macos",
        ("x86_64", "macos") => "x86_64-macos",
        ("aarch64", "linux") => "aarch64-linux",
        ("x86_64", "linux") => "x86_64-linux",
        ("x86_64", "windows") => "x86_64-windows",
        ("aarch64", "windows") => "aarch64-windows",
        _ => "",
    }
}

fn zig_dir(app: &dyn Env) -> Result<PathBuf, String> {
    Ok(app.data_dir()?.join("zig").join(ZIG_VERSION))
}

fn zig_exe(app: &dyn Env) -> Option<PathBuf> {
    let p = zig_dir(app).ok()?.join(if cfg!(windows) { "zig.exe" } else { "zig" });
    p.is_file().then_some(p)
}

/// On macOS, /usr/bin/clang is a stub that offers to install the command line tools when they're
/// missing: it's a compiler only when xcode-select names a developer folder.
fn have_xcode_tools() -> bool {
    !cfg!(target_os = "macos") || output("xcode-select", &["-p"]).is_some_and(|p| Path::new(&p).is_dir())
}

/// The compiler for the module: clang or cc when the computer has one (Xcode's command line tools,
/// a Linux distribution's), else the launcher's zig. The command and what to call it.
pub fn compiler(app: &dyn Env) -> Option<(Vec<OsString>, String)> {
    // EV_CC=zig: the launcher's zig even where there is clang (to check the path players without one take)
    if !cfg!(windows) && std::env::var("EV_CC").as_deref() != Ok("zig") && have_xcode_tools() {
        for cc in ["clang", "cc"] {
            if let Some(v) = output(cc, &["--version"]) {
                return Some((vec![cc.into()], v.lines().next().unwrap_or(cc).to_string()));
            }
        }
    }
    zig_exe(app).map(|z| (vec![z.into_os_string(), "cc".into()], format!("zig {ZIG_VERSION} (the launcher's)")))
}

#[derive(Serialize, Clone)]
pub struct Compiler {
    pub ok: bool,
    pub name: String,
    /// the launcher can download zig for this computer
    pub can_download: bool,
}

pub fn compiler_status(app: &dyn Env) -> Compiler {
    let cc = compiler(app);
    Compiler { ok: cc.is_some(), name: cc.map(|(_, n)| n).unwrap_or_default(), can_download: !zig_target().is_empty() }
}

// --- making the game -----------------------------------------------------------------------------

/// The build while it runs, so the window can cancel it.
#[derive(Default)]
pub struct Building {
    children: Mutex<Vec<Arc<Mutex<Child>>>>,
    pub cancelled: AtomicBool,
}

fn copy_tree(src: &Path, dst: &Path, files: &[PathBuf]) -> Result<(), String> {
    for rel in files {
        let to = dst.join(rel);
        if let Some(parent) = to.parent() {
            fs::create_dir_all(parent).map_err(|e| e.to_string())?;
        }
        fs::copy(src.join(rel), &to).map_err(|e| format!("{}: {e}", rel.display()))?;
    }
    Ok(())
}

/// Runs one compiler command to the end, killable from cancel(); its output goes to the log when it
/// fails.
fn run_cc(app: &dyn Env, building: &Building, mut cmd: Command, what: &str) -> Result<(), String> {
    if building.cancelled.load(Ordering::Relaxed) {
        return Err("Canceled.".into());
    }
    cmd.stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::piped());
    let mut child = cmd.spawn().map_err(|e| format!("Cannot start the compiler: {e}"))?;
    // read as it comes: a compiler with a lot to say would otherwise fill the pipe and wait forever
    let mut stderr = child.stderr.take().unwrap();
    let reader = thread::spawn(move || {
        let mut text = String::new();
        let _ = stderr.read_to_string(&mut text);
        text
    });
    let child = Arc::new(Mutex::new(child));
    building.children.lock().unwrap().push(child.clone());
    let out = loop {
        if let Some(status) = child.lock().unwrap().try_wait().map_err(|e| e.to_string())? {
            break status;
        }
        thread::sleep(std::time::Duration::from_millis(50));
    };
    building.children.lock().unwrap().retain(|c| !Arc::ptr_eq(c, &child));
    let text = reader.join().unwrap_or_default();
    if building.cancelled.load(Ordering::Relaxed) {
        return Err("Canceled.".into());
    }
    if !out.success() {
        for line in text.lines().take(40) {
            app.log(line);
        }
        return Err(format!("The compiler failed on {what}."));
    }
    Ok(())
}

/// The flags every file of the module is compiled with (tools/build.py's GEN_FLAGS, and module()'s).
fn module_cflags() -> Vec<&'static str> {
    vec![
        "-O2", "-g0", "-std=c11", "-DRT_GUEST_WINDOW", "-fno-strict-aliasing", "-fPIC", "-fvisibility=hidden", "-I", "runtime",
        "-I", "generated/c", "-Wno-unused-label", "-Wno-unused-variable", "-Wno-unused-but-set-variable",
        "-Wno-unused-function", "-Wno-parentheses-equality", "-Wno-unreachable-code",
    ]
}

/// How many files to compile at once: the largest takes about 1.6 GB at -O2, so one per 5 GB of
/// memory (3 on a 16 GB Mac), and no more than the cores.
fn workers() -> usize {
    let cores = thread::available_parallelism().map(|n| n.get()).unwrap_or(4);
    let mem_gb = if cfg!(target_os = "macos") {
        output("sysctl", &["-n", "hw.memsize"]).and_then(|s| s.parse::<u64>().ok()).map(|b| b >> 30)
    } else if cfg!(windows) {
        let ask = "(Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory";
        output("powershell.exe", &["-NoProfile", "-NonInteractive", "-Command", ask]).and_then(|s| s.parse::<u64>().ok()).map(|b| b >> 30)
    } else {
        fs::read_to_string("/proc/meminfo").ok().and_then(|t| {
            t.lines().find(|l| l.starts_with("MemTotal:")).and_then(|l| l.split_whitespace().nth(1)).and_then(|k| k.parse::<u64>().ok()).map(|k| k >> 20)
        })
    };
    let by_mem = mem_gb.map(|g| (g / 5).max(1) as usize).unwrap_or(2);
    cores.min(by_mem).max(1)
}

pub fn build(app: &dyn Env, building: &Building, game: &Path) -> Result<String, String> {
    let engine = app.engine_dir();
    let hash = engine_hash(&engine);
    let b = identify(&engine, game)?;
    let label = b.label.clone();
    let data = app.data_dir()?;
    let work = data.join("work");
    let games = data.join("games");
    let out = games.join(format!("{label}.new"));
    let (cc, cc_name) = compiler(app).ok_or("No C compiler: get one first.")?;

    app.progress(0.0, "Copying the engine…".into());
    let _ = fs::remove_dir_all(&work);
    copy_tree(&engine, &work, &engine_files(&engine))?;

    // the translation, in process: the same as the README's ev-recomp command
    app.progress(0.01, "Translating EV Nova.exe…".into());
    let gen = work.join("generated/c");
    fs::create_dir_all(&gen).map_err(|e| e.to_string())?;
    let exe = game.join("EV Nova.exe");
    let mut opts = xi_recomp::recomp::Options::new(work.join("meta").join(&b.meta), exe.clone(), exe, gen.clone());
    if !b.patches.is_empty() {
        opts.patches = Some(work.join("meta").join(&b.patches));
    }
    for h in &b.hooks {
        if let Some((name, addr)) = h.split_once('=') {
            if let Ok(a) = u64::from_str_radix(addr.trim_start_matches("0x"), 16) {
                opts.hooks.push((name.to_string(), a));
            }
        }
    }
    let mut last = std::time::Instant::now();
    let mut on = |ev: xi_recomp::Event| match ev {
        xi_recomp::Event::Progress { done, total, .. } => {
            if last.elapsed().as_millis() < 100 && done < total {
                return;
            }
            last = std::time::Instant::now();
            let f = if total > 0 { done as f64 / total as f64 } else { 0.0 };
            app.progress(0.01 + 0.07 * f, format!("Translating EV Nova.exe ({done} of {total} functions)…"));
        }
        xi_recomp::Event::Message(m) => app.log(m),
    };
    xi_recomp::recomp::run(&opts, &mut on).map_err(|e| format!("Translating: {e}"))?;
    if building.cancelled.load(Ordering::Relaxed) {
        return Err("Canceled.".into());
    }

    // compiled into the module, a few files at a time
    let mut jobs: Vec<(PathBuf, Vec<String>)> = Vec::new();
    let mut files: Vec<PathBuf> = fs::read_dir(&gen).map_err(|e| format!("{}: {e}", gen.display()))?
        .flatten().map(|e| e.path()).filter(|p| p.extension().is_some_and(|x| x == "c")).collect();
    // the biggest first, so the last to finish isn't the longest
    files.sort_by_key(|p| std::cmp::Reverse(fs::metadata(p).map(|m| m.len()).unwrap_or(0)));
    for f in files {
        jobs.push((f, Vec::new()));
    }
    let mut module_defs = vec![format!("-DXI_GAME_BUILD=\"{label}\"")];
    if b.hooks.iter().any(|h| h.starts_with("hector=")) {
        module_defs.push("-DEV_HOOK_HECTOR".into());
    }
    jobs.push((work.join("runtime/xi_module.c"), module_defs));
    let objdir = work.join("obj");
    fs::create_dir_all(&objdir).map_err(|e| e.to_string())?;
    let objs: Vec<PathBuf> = jobs.iter().enumerate().map(|(i, (src, _))| {
        objdir.join(format!("{i:03}-{}.o", src.file_stem().unwrap().to_string_lossy()))
    }).collect();
    // Objects by what made them (the compiler, its flags, the file and the headers): a file made
    // before isn't compiled again. A launcher update usually changes a few of the translation's
    // files; the rest come from <data>/cache/obj (pruned below).
    let cache = data.join("cache").join("obj");
    let headers = {
        let mut h = Sha256::new();
        let mut hs: Vec<PathBuf> = fs::read_dir(work.join("runtime")).map(|rd| rd.flatten().map(|e| e.path()).filter(|p| p.extension().is_some_and(|x| x == "h")).collect()).unwrap_or_default();
        hs.push(gen.join("funcs.h"));
        hs.sort();
        for p in hs {
            h.update(p.file_name().unwrap().to_string_lossy().as_bytes());
            h.update(fs::read(&p).unwrap_or_default());
        }
        h.finalize().to_vec()
    };
    let flags = module_cflags().join(" ");
    let keys: Vec<String> = jobs
        .iter()
        .map(|(src, extra)| {
            let mut h = Sha256::new();
            h.update(cc_name.as_bytes());
            h.update(flags.as_bytes());
            h.update(extra.join(" ").as_bytes());
            h.update(&headers);
            h.update(fs::read(src).unwrap_or_default());
            hex(&h.finalize())
        })
        .collect();
    let hits = AtomicUsize::new(0);
    let nworkers = workers();
    app.log(&format!("compiling {} files with {cc_name}, {nworkers} at a time", jobs.len()));
    app.progress(0.08, format!("Compiling the game (0 of {})…", jobs.len()));
    let next = AtomicUsize::new(0);
    let done = AtomicUsize::new(0);
    let failed: Mutex<Option<String>> = Mutex::new(None);
    thread::scope(|scope| {
        for _ in 0..nworkers {
            scope.spawn(|| loop {
                let i = next.fetch_add(1, Ordering::Relaxed);
                if i >= jobs.len() || failed.lock().unwrap().is_some() {
                    return;
                }
                let (src, extra) = &jobs[i];
                let cached = cache.join(&keys[i][..2]).join(format!("{}.o", keys[i]));
                if cached.is_file() && fs::copy(&cached, &objs[i]).is_ok() {
                    hits.fetch_add(1, Ordering::Relaxed);
                } else {
                    let mut c = command(&cc[0]);
                    c.args(&cc[1..]).arg("-c").args(module_cflags()).args(extra).arg(src).arg("-o").arg(&objs[i]).current_dir(&work);
                    if let Err(e) = run_cc(app, building, c, &src.file_name().unwrap().to_string_lossy()) {
                        failed.lock().unwrap().get_or_insert(e);
                        return;
                    }
                    let _ = fs::create_dir_all(cached.parent().unwrap());
                    let tmp = cached.with_extension(format!("tmp{i}"));
                    if fs::copy(&objs[i], &tmp).is_ok() {
                        let _ = fs::rename(&tmp, &cached);
                    }
                }
                let d = done.fetch_add(1, Ordering::Relaxed) + 1;
                app.progress(0.08 + 0.87 * d as f64 / jobs.len() as f64, format!("Compiling the game ({d} of {})…", jobs.len()));
            });
        }
    });
    if let Some(e) = failed.into_inner().unwrap() {
        return Err(e);
    }
    let hits = hits.into_inner();
    if hits > 0 {
        app.log(&format!("{hits} of {} files were made before (the cache)", jobs.len()));
    }

    app.progress(0.96, "Linking…".into());
    let _ = fs::remove_dir_all(&out);
    fs::create_dir_all(&out).map_err(|e| e.to_string())?;
    let mut c = command(&cc[0]);
    c.args(&cc[1..]);
    if cfg!(target_os = "macos") {
        c.arg("-dynamiclib").arg(format!("-Wl,-install_name,@rpath/{MODULE_NAME}"));
    } else {
        c.arg("-shared");
    }
    c.arg("-o").arg(out.join(MODULE_NAME)).args(&objs);
    if !cfg!(windows) {
        c.arg("-lm");
    }
    run_cc(app, building, c, "the link")?;

    let info = serde_json::json!({
        "build": label, "name": b.name, "exe_sha256": b.sha256, "module": MODULE_NAME, "compiler": cc_name,
        "game": game.to_string_lossy(),
    });
    fs::write(out.join("build.json"), serde_json::to_string_pretty(&info).unwrap()).map_err(|e| e.to_string())?;
    fs::write(out.join("engine.txt"), &hash).map_err(|e| e.to_string())?;
    fs::write(out.join("objects.txt"), keys.join("\n")).map_err(|e| e.to_string())?;
    let dest = games.join(&label);
    let _ = fs::remove_dir_all(&dest);
    fs::rename(&out, &dest).map_err(|e| e.to_string())?;
    prune_cache(&cache, &games);
    // the translation and objects (hundreds of MB) aren't needed once the game is made
    let _ = fs::remove_dir_all(&work);
    app.progress(1.0, "Ready".into());
    Ok(format!("EV Nova is ready ({}).", b.name))
}

/// Drops the cached objects no game made here still uses (each game lists its own, objects.txt).
fn prune_cache(cache: &Path, games: &Path) {
    let mut keep = std::collections::HashSet::new();
    for g in fs::read_dir(games).into_iter().flatten().flatten() {
        if let Ok(t) = fs::read_to_string(g.path().join("objects.txt")) {
            keep.extend(t.lines().map(str::to_string));
        }
    }
    for d in fs::read_dir(cache).into_iter().flatten().flatten() {
        for f in fs::read_dir(d.path()).into_iter().flatten().flatten() {
            let name = f.file_name().to_string_lossy().into_owned();
            if !keep.contains(name.trim_end_matches(".o")) {
                let _ = fs::remove_file(f.path());
            }
        }
    }
}

pub fn cancel(building: &Building) {
    building.cancelled.store(true, Ordering::Relaxed);
    for child in building.children.lock().unwrap().iter() {
        let _ = child.lock().unwrap().kill();
    }
}

/// Gets zig: ziglang.org's build for this computer, checked against the SHA-256 its index gives,
/// unpacked into <data>/zig/<version>.
pub fn download_zig(app: &dyn Env, building: &Building) -> Result<String, String> {
    let target = zig_target();
    if target.is_empty() {
        return Err("There's no zig for this kind of computer; install clang.".into());
    }
    app.log("> https://ziglang.org/download/index.json");
    let index: serde_json::Value = ureq::get("https://ziglang.org/download/index.json")
        .call().map_err(|e| format!("ziglang.org: {e}"))?
        .into_json().map_err(|e| format!("ziglang.org: {e}"))?;
    let entry = &index[ZIG_VERSION][target];
    let (url, sha, size) = (
        entry["tarball"].as_str().ok_or(format!("ziglang.org has no zig {ZIG_VERSION} for {target}"))?,
        entry["shasum"].as_str().unwrap_or_default().to_string(),
        entry["size"].as_str().and_then(|s| s.parse::<u64>().ok()).unwrap_or(0),
    );
    app.log(&format!("> {url}"));
    let resp = ureq::get(url).call().map_err(|e| format!("{url}: {e}"))?;
    let mut reader = resp.into_reader();
    let mut bytes = Vec::with_capacity(size as usize);
    let mut buf = vec![0u8; 1 << 16];
    loop {
        if building.cancelled.load(Ordering::Relaxed) {
            return Err("Canceled.".into());
        }
        let n = reader.read(&mut buf).map_err(|e| format!("{url}: {e}"))?;
        if n == 0 {
            break;
        }
        bytes.extend_from_slice(&buf[..n]);
        if size > 0 {
            app.progress(0.9 * bytes.len() as f64 / size as f64, format!("Downloading zig… {} of {} MB", bytes.len() >> 20, size >> 20));
        }
    }
    let got = hex(&Sha256::digest(&bytes));
    if got != sha {
        return Err(format!("The zig download doesn't match ziglang.org's checksum ({got}, expected {sha}); not using it."));
    }
    app.progress(0.92, "Unpacking zig…".into());
    let dir = zig_dir(app)?;
    let tmp = dir.with_extension("tmp");
    let _ = fs::remove_dir_all(&tmp);
    fs::create_dir_all(&tmp).map_err(|e| e.to_string())?;
    if url.ends_with(".zip") {
        let mut z = zip::ZipArchive::new(std::io::Cursor::new(bytes)).map_err(|e| format!("zig: {e}"))?;
        z.extract(&tmp).map_err(|e| format!("zig: {e}"))?;
    } else {
        let mut t = tar::Archive::new(xz2::read::XzDecoder::new(std::io::Cursor::new(bytes)));
        t.unpack(&tmp).map_err(|e| format!("zig: {e}"))?;
    }
    // the archive holds one folder, zig-<target>-<version>
    let inner = fs::read_dir(&tmp).map_err(|e| e.to_string())?.flatten().map(|e| e.path()).find(|p| p.is_dir()).ok_or("zig: an empty archive")?;
    let _ = fs::remove_dir_all(&dir);
    fs::rename(&inner, &dir).map_err(|e| e.to_string())?;
    let _ = fs::remove_dir_all(&tmp);
    app.progress(1.0, "zig is ready".into());
    Ok(format!("zig {ZIG_VERSION} is ready."))
}
