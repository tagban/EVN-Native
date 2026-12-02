//! EV Nova: the launcher (docs/PLAN.md, *The launcher*). It gets the game (the player's own EV Nova
//! folder, or EV Nova Community Edition downloaded), makes the native game from its EV Nova.exe on this
//! computer (setup.rs), picks the edition and its plug-ins (editions.rs), and plays it (game.rs).
//!
//! Also runs without its window, for tests and scripts:
//!   EV Nova --identify <EV Nova folder>     which build its EV Nova.exe is
//!   EV Nova --make-game <EV Nova folder>    makes the game for it, progress on the terminal
//!   EV Nova --invoke <request> [JSON]       one of evedit.rs's requests (the Archive, waiting
//!                                           plug-ins, votes, the owner's tools), answered as JSON
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod archive;
mod convert;
mod editions;
mod evedit;
mod fetch;
mod game;
mod setup;
mod update;

use serde::{Deserialize, Serialize};
use setup::{Building, Env};
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::Ordering;
use std::sync::{Arc, Mutex};
use std::thread;
use tauri::{AppHandle, Emitter, Manager};

#[derive(Serialize, Deserialize, Default, Clone)]
struct Config {
    /// the EV Nova folder the game is made from and plays against
    #[serde(default)]
    game_dir: String,
    /// the edition last played
    #[serde(default)]
    edition: String,
}

fn config_path(app: &dyn Env) -> Result<PathBuf, String> {
    Ok(app.data_dir()?.join("config.json"))
}

fn load_config(app: &dyn Env) -> Config {
    config_path(app).ok().and_then(|p| fs::read_to_string(p).ok()).and_then(|t| serde_json::from_str(&t).ok()).unwrap_or_default()
}

fn save_config(app: &dyn Env, c: &Config) -> Result<(), String> {
    let p = config_path(app)?;
    fs::create_dir_all(p.parent().unwrap()).map_err(|e| e.to_string())?;
    fs::write(p, serde_json::to_string_pretty(c).unwrap()).map_err(|e| e.to_string())
}

/// The launcher's window as the setup's surroundings: progress and log lines go to it as events.
impl Env for AppHandle {
    /// the app's data folder, or EV_LAUNCHER_DATA's (tests)
    fn data_dir(&self) -> Result<PathBuf, String> {
        if let Some(d) = std::env::var_os("EV_LAUNCHER_DATA").filter(|d| !d.is_empty()) {
            return Ok(PathBuf::from(d));
        }
        self.path().app_data_dir().map_err(|e| e.to_string())
    }
    fn engine_dir(&self) -> PathBuf {
        if let Ok(p) = self.path().resolve("engine", tauri::path::BaseDirectory::Resource) {
            if p.join("runtime/xi_module.c").exists() {
                return p;
            }
        }
        setup::repo_engine()
    }
    fn progress(&self, fraction: f64, step: String) {
        let _ = self.emit("task-progress", Progress { fraction: fraction.clamp(0.0, 1.0), step });
    }
    fn log(&self, line: &str) {
        let _ = self.emit("task-log", line.to_string());
    }
}

fn shipped_mirror(app: &AppHandle) -> PathBuf {
    app.path()
        .resolve("mirror.json", tauri::path::BaseDirectory::Resource)
        .ok()
        .filter(|p| p.is_file())
        .unwrap_or_else(|| PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../mirror.json"))
}

#[derive(Serialize, Clone)]
struct Progress {
    fraction: f64,
    step: String,
}

#[derive(Serialize, Clone)]
struct Done {
    task: String,
    ok: bool,
    message: String,
}

/// What runs in the background: one task at a time (a download or making the game), and the game.
#[derive(Default)]
struct Tasks {
    building: Arc<Building>,
    task: Mutex<Option<String>>,
    running: Arc<Mutex<bool>>,
}

#[derive(Serialize)]
struct GameInfo {
    dir: String,
    ok: bool,
    error: String,
    name: String,
    label: String,
    /// downloaded by the launcher (else the player's own folder)
    downloaded: bool,
}

#[derive(Serialize)]
struct State {
    version: String,
    /// "macos", "windows" or "linux": what the window words for this computer
    os: String,
    home: String,
    data: String,
    game: GameInfo,
    made: bool,
    outdated: bool,
    compiler: setup::Compiler,
    /// EV Nova Community Edition's download size, for the button
    ce_size: u64,
    editions: Vec<editions::Edition>,
    edition: String,
    plugins: Vec<editions::Plugin>,
    task: Option<String>,
    running: bool,
    display: editions::Display,
}

fn game_info(app: &AppHandle, cfg: &Config) -> GameInfo {
    let data = app.data_dir().unwrap_or_default();
    let mut g = GameInfo { dir: cfg.game_dir.clone(), ok: false, error: String::new(), name: String::new(), label: String::new(),
                           downloaded: !cfg.game_dir.is_empty() && Path::new(&cfg.game_dir).starts_with(data.join("game")) };
    if cfg.game_dir.is_empty() {
        return g;
    }
    match setup::identify(&app.engine_dir(), Path::new(&cfg.game_dir)) {
        Ok(b) => {
            g.ok = true;
            g.name = b.name;
            g.label = b.label;
        }
        Err(e) => g.error = e,
    }
    g
}

#[tauri::command]
fn state(app: AppHandle, tasks: tauri::State<Tasks>) -> State {
    let cfg = load_config(&app);
    let game = game_info(&app, &cfg);
    let (made, outdated) = if game.ok {
        setup::made_game(&app, &game.label).map(|(_, old)| (true, old)).unwrap_or((false, false))
    } else {
        (false, false)
    };
    let mirror = fetch::list(&app, &shipped_mirror(&app));
    let editions = editions::list(&mirror);
    let edition = if editions.iter().any(|e| e.name == cfg.edition && e.installed) { cfg.edition.clone() } else { "EV Nova".into() };
    State {
        version: app.package_info().version.to_string(),
        os: std::env::consts::OS.to_string(),
        home: editions::home().to_string_lossy().into_owned(),
        data: app.data_dir().unwrap_or_default().to_string_lossy().into_owned(),
        made,
        outdated,
        compiler: setup::compiler_status(&app),
        ce_size: mirror.iter().find(|f| f.kind == "game").map(|f| f.size).unwrap_or(0),
        plugins: editions::plugins(&edition),
        editions,
        edition,
        game,
        task: tasks.task.lock().unwrap().clone(),
        running: *tasks.running.lock().unwrap(),
        display: editions::display(),
    }
}

/// Runs a task in the background, one at a time; its end is the "task-done" event.
fn spawn_task(app: AppHandle, tasks: &Tasks, name: &str, f: impl FnOnce(&AppHandle, &Building) -> Result<String, String> + Send + 'static) -> Result<(), String> {
    {
        let mut t = tasks.task.lock().unwrap();
        if let Some(busy) = t.as_ref() {
            return Err(format!("Busy: {busy}."));
        }
        *t = Some(name.to_string());
    }
    let building = tasks.building.clone();
    building.cancelled.store(false, Ordering::Relaxed);
    let name = name.to_string();
    thread::spawn(move || {
        let result = f(&app, &building);
        *app.state::<Tasks>().task.lock().unwrap() = None;
        let (ok, message) = match result {
            Ok(m) => (true, m),
            Err(m) => (false, m),
        };
        let _ = app.emit("task-done", Done { task: name, ok, message });
    });
    Ok(())
}

#[tauri::command]
fn choose_folder(app: AppHandle, path: String) -> Result<String, String> {
    let dir = setup::normalize_game_folder(Path::new(&path)).ok_or("That folder has no EV Nova.exe. Choose the EV Nova folder.")?;
    let b = setup::identify(&app.engine_dir(), &dir)?;
    let mut cfg = load_config(&app);
    cfg.game_dir = dir.to_string_lossy().into_owned();
    save_config(&app, &cfg)?;
    let n = editions::copy_own(&dir);
    Ok(if n > 0 {
        format!("{} found. {n} of its plug-ins and pilots were copied into {}.", b.name, editions::edition_dir("EV Nova").display())
    } else {
        format!("{} found.", b.name)
    })
}

#[tauri::command]
fn download_game(app: AppHandle, tasks: tauri::State<Tasks>) -> Result<(), String> {
    spawn_task(app, &tasks, "download", |app, building| {
        fetch::refresh(app);
        let mirror = fetch::list(app, &shipped_mirror(app));
        let f = mirror.iter().find(|f| f.kind == "game").ok_or("The download list names no game.")?.clone();
        let data = app.data_dir()?;
        let zip = data.join("downloads").join(&f.file);
        fetch::download(app, &building.cancelled, &f, &zip, "Downloading EV Nova…")?;
        app.progress(0.96, "Unpacking…".into());
        let into = data.join("game");
        fetch::unzip(&zip, &into)?;
        let _ = fs::remove_file(&zip);
        let dir = setup::normalize_game_folder(&into).ok_or("The download has no EV Nova.exe in it.")?;
        let b = setup::identify(&app.engine_dir(), &dir)?;
        let mut cfg = load_config(app);
        cfg.game_dir = dir.to_string_lossy().into_owned();
        save_config(app, &cfg)?;
        app.progress(1.0, "Downloaded".into());
        Ok(format!("{} downloaded.", b.name))
    })
}

#[tauri::command]
fn make_game(app: AppHandle, tasks: tauri::State<Tasks>) -> Result<(), String> {
    let cfg = load_config(&app);
    if cfg.game_dir.is_empty() {
        return Err("Get the game first.".into());
    }
    let dir = PathBuf::from(cfg.game_dir);
    spawn_task(app, &tasks, "make", move |app, building| setup::build(app, building, &dir))
}

#[tauri::command]
fn get_compiler(app: AppHandle, tasks: tauri::State<Tasks>) -> Result<(), String> {
    if setup::compiler(&app).is_some() {
        return Err("There's already a C compiler.".into());
    }
    spawn_task(app, &tasks, "compiler", |app, building| setup::download_zig(app, building))
}

#[tauri::command]
fn install_xcode_tools() -> Result<(), String> {
    setup::command("xcode-select").arg("--install").spawn().map(|_| ()).map_err(|e| e.to_string())
}

#[tauri::command]
fn cancel(tasks: tauri::State<Tasks>) {
    setup::cancel(&tasks.building);
}

#[tauri::command]
fn set_edition(app: AppHandle, tasks: tauri::State<Tasks>, name: String) -> Result<bool, String> {
    let mirror = fetch::list(&app, &shipped_mirror(&app));
    let ed = editions::list(&mirror).into_iter().find(|e| e.name == name).ok_or("No such edition.")?;
    if ed.installed {
        let mut cfg = load_config(&app);
        cfg.edition = name;
        save_config(&app, &cfg)?;
        return Ok(true);
    }
    // a TC not here yet: downloaded into its edition's folder, kept as a zip (the game reads it in place)
    let id = ed.tc.clone().ok_or("No download for this edition.")?;
    spawn_task(app, &tasks, "edition", move |app, building| {
        fetch::refresh(app);
        let mirror = fetch::list(app, &shipped_mirror(app));
        let f = mirror.iter().find(|f| f.id == id).ok_or(format!("The download list has no {}.", ed.name))?.clone();
        let dir = editions::edition_dir(&ed.name);
        fetch::download(app, &building.cancelled, &f, &dir.join(&f.file), &format!("Downloading {}…", f.name))?;
        let mut cfg = load_config(app);
        cfg.edition = ed.name.clone();
        save_config(app, &cfg)?;
        app.progress(1.0, "Downloaded".into());
        Ok(format!("{} downloaded.", f.name))
    })?;
    Ok(false)
}

#[tauri::command]
fn set_plugin(app: AppHandle, name: String, on: bool) -> Result<(), String> {
    let cfg = load_config(&app);
    let ed = if cfg.edition.is_empty() { "EV Nova".to_string() } else { cfg.edition };
    editions::set_plugin(&ed, &name, on)
}

/// evedit.net and the Archive (evedit.rs, archive.rs): one request by name, off the main thread,
/// since most go over the network.
#[tauri::command(async)]
fn evedit(app: AppHandle, cmd: String, args: serde_json::Value) -> Result<serde_json::Value, String> {
    let cfg = load_config(&app);
    let ed = if cfg.edition.is_empty() { "EV Nova".to_string() } else { cfg.edition };
    let game = (!cfg.game_dir.is_empty()).then(|| PathBuf::from(&cfg.game_dir));
    evedit::dispatch(&app, &cmd, &args, &ed, game.as_deref())
}

#[tauri::command]
fn set_display(window: bool, zoom: u32) -> Result<(), String> {
    editions::set_display(&editions::Display { window, zoom })
}

#[tauri::command]
fn open_folder(app: AppHandle, which: String) -> Result<(), String> {
    let cfg = load_config(&app);
    let ed = if cfg.edition.is_empty() { "EV Nova".to_string() } else { cfg.edition };
    let p = match which.as_str() {
        "plugins" => editions::edition_dir(&ed).join("Plugins"),
        "pilots" => editions::edition_dir(&ed).join("Pilots"),
        "log" => app.data_dir()?.join("logs"),
        _ => editions::home(),
    };
    fs::create_dir_all(&p).map_err(|e| e.to_string())?;
    setup::open_on_desktop(&p)
}

/// A newer launcher on GitHub's releases, or None (update.rs). `force` asks GitHub now; otherwise
/// the answer is at most 12 hours old.
#[tauri::command]
async fn check_update(app: AppHandle, force: bool) -> Result<Option<update::Release>, String> {
    let data = app.data_dir()?;
    let current = app.package_info().version.to_string();
    tauri::async_runtime::spawn_blocking(move || update::check(&data, &current, force)).await.map_err(|e| e.to_string())?
}

/// Opens a page of this project's releases in the browser (the new version's).
#[tauri::command]
fn open_release(url: String) -> Result<(), String> {
    if !update::ours(&url) {
        return Err("not one of EVN-Native's releases".into());
    }
    setup::open_on_desktop(&url)
}

/// The launcher's window shown (and in the Dock) or not, on the main thread.
fn dock(app: &AppHandle, show: bool) {
    let h = app.clone();
    let _ = app.run_on_main_thread(move || {
        #[cfg(target_os = "macos")]
        let _ = h.set_activation_policy(if show { tauri::ActivationPolicy::Regular } else { tauri::ActivationPolicy::Accessory });
        if let Some(w) = h.get_webview_window("main") {
            if show {
                let _ = w.show();
                let _ = w.set_focus();
            } else {
                let _ = w.hide();
            }
        }
    });
}

#[tauri::command]
fn play(app: AppHandle, tasks: tauri::State<Tasks>) -> Result<(), String> {
    if *tasks.running.lock().unwrap() {
        return Err("EV Nova is already running.".into());
    }
    let cfg = load_config(&app);
    let b = setup::identify(&app.engine_dir(), Path::new(&cfg.game_dir))?;
    let (module, _) = setup::made_game(&app, &b.label).ok_or("Make the game first.")?;
    let edition = if cfg.edition.is_empty() { "EV Nova".to_string() } else { cfg.edition.clone() };
    let data = app.data_dir()?;
    let resources = app.path().resource_dir().ok();
    let mut child = game::start(&data, resources.as_deref(), Path::new(&cfg.game_dir), &module, &edition)?;
    *tasks.running.lock().unwrap() = true;
    // the launcher steps aside: its window hidden and, on macOS, out of the Dock, so the game is
    // the one EV Nova there
    dock(&app, false);
    let running = tasks.running.clone();
    let started = std::time::Instant::now();
    thread::spawn(move || {
        let status = child.wait();
        *running.lock().unwrap() = false;
        dock(&app, true);
        let ok = status.as_ref().map(|s| s.success()).unwrap_or(false);
        // a game that stops at once didn't start: say why
        let message = if ok || started.elapsed().as_secs() > 20 { String::new() } else { game::log_tail(&data, 12) };
        let _ = app.emit("game-ended", Done { task: "play".into(), ok: ok || message.is_empty(), message });
    });
    Ok(())
}

// --- without the window --------------------------------------------------------------------------

/// The terminal as the setup's surroundings (--make-game): the data folder is the app's, unless
/// EV_LAUNCHER_DATA names another.
struct Terminal {
    data: PathBuf,
}

impl Env for Terminal {
    fn data_dir(&self) -> Result<PathBuf, String> {
        Ok(self.data.clone())
    }
    fn engine_dir(&self) -> PathBuf {
        // beside the program in the app (Contents/Resources/engine), else the repository
        let res = std::env::current_exe().ok().and_then(|e| e.parent().map(|p| p.join("../Resources/engine")));
        res.filter(|p| p.join("runtime/xi_module.c").exists()).unwrap_or_else(setup::repo_engine)
    }
    fn progress(&self, fraction: f64, step: String) {
        println!("[{:3.0}%] {step}", fraction * 100.0);
    }
    fn log(&self, line: &str) {
        println!("  {line}");
    }
}

fn terminal(args: &[String]) -> Option<i32> {
    let cmd = args.get(1)?.as_str();
    if cmd == "--invoke" {
        return Some(invoke(args));
    }
    if !matches!(cmd, "--identify" | "--make-game") {
        return None;
    }
    let Some(folder) = args.get(2) else {
        eprintln!("usage: {cmd} <EV Nova folder>");
        return Some(2);
    };
    let data = terminal_data_dir();
    let env = Terminal { data };
    let Some(dir) = setup::normalize_game_folder(Path::new(folder)) else {
        eprintln!("{folder}: no EV Nova.exe there");
        return Some(1);
    };
    let r = match cmd {
        "--identify" => setup::identify(&env.engine_dir(), &dir).map(|b| format!("{} ({}), SHA-256 {}", b.name, b.label, b.sha256)),
        _ => setup::build(&env, &Building::default(), &dir),
    };
    match r {
        Ok(m) => {
            println!("{m}");
            Some(0)
        }
        Err(e) => {
            eprintln!("{e}");
            Some(1)
        }
    }
}

/// The launcher's data folder when it runs in a terminal (--invoke, --make-game): EV_LAUNCHER_DATA,
/// else where the app keeps it (Tauri's app data folder: the identifier in the system's place for it).
fn terminal_data_dir() -> PathBuf {
    if let Some(d) = std::env::var_os("EV_LAUNCHER_DATA").filter(|d| !d.is_empty()) {
        return PathBuf::from(d);
    }
    let var = |k: &str| std::env::var_os(k).filter(|v| !v.is_empty()).map(PathBuf::from);
    let base = if cfg!(target_os = "macos") {
        var("HOME").unwrap_or_default().join("Library/Application Support")
    } else if cfg!(windows) {
        var("APPDATA").unwrap_or_default()
    } else {
        var("XDG_DATA_HOME").unwrap_or_else(|| var("HOME").unwrap_or_default().join(".local/share"))
    };
    base.join("net.evedit.evnova")
}

/// --invoke's surroundings: stdout is its one JSON answer, so the log goes to stderr.
struct Invoked(Terminal);

impl Env for Invoked {
    fn data_dir(&self) -> Result<PathBuf, String> {
        self.0.data_dir()
    }
    fn engine_dir(&self) -> PathBuf {
        self.0.engine_dir()
    }
    fn progress(&self, fraction: f64, step: String) {
        eprintln!("[{:3.0}%] {step}", fraction * 100.0);
    }
    fn log(&self, line: &str) {
        eprintln!("  {line}");
    }
}

/// `--invoke <request> [JSON]`: an evedit.rs request as the window makes it, with the data folder
/// and config of the launcher (or EV_LAUNCHER_DATA's), for scripts and tests. Also `plugins` and
/// `set_plugin` {name, on}, for the edition being played.
fn invoke(args: &[String]) -> i32 {
    let data = terminal_data_dir();
    let env = Invoked(Terminal { data });
    let Some(req) = args.get(2) else {
        eprintln!("usage: --invoke <request> [JSON arguments]");
        return 2;
    };
    let a: serde_json::Value = match args.get(3).map(|t| serde_json::from_str(t)) {
        None => serde_json::json!({}),
        Some(Ok(v)) => v,
        Some(Err(e)) => {
            eprintln!("arguments: {e}");
            return 2;
        }
    };
    let cfg = load_config(&env);
    let ed = if cfg.edition.is_empty() { "EV Nova".to_string() } else { cfg.edition };
    let game = (!cfg.game_dir.is_empty()).then(|| PathBuf::from(&cfg.game_dir));
    let r = match req.as_str() {
        "plugins" => Ok(serde_json::json!({ "edition": ed, "plugins": editions::plugins(&ed) })),
        "set_plugin" => editions::set_plugin(&ed, a["name"].as_str().unwrap_or(""), a["on"].as_bool().unwrap_or(false)).map(|_| serde_json::json!({})),
        _ => evedit::dispatch(&env, req, &a, &ed, game.as_deref()),
    };
    match r {
        Ok(v) => {
            println!("{}", serde_json::to_string(&v).unwrap());
            0
        }
        Err(e) => {
            println!("{}", serde_json::json!({ "error": e }));
            1
        }
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if let Some(code) = terminal(&args) {
        std::process::exit(code);
    }
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .manage(Tasks::default())
        .setup(|app| {
            // the download list, refreshed quietly in the background
            let handle = app.handle().clone();
            thread::spawn(move || fetch::refresh(&handle));
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            state,
            choose_folder,
            download_game,
            make_game,
            get_compiler,
            install_xcode_tools,
            cancel,
            set_edition,
            set_plugin,
            set_display,
            open_folder,
            check_update,
            open_release,
            evedit,
            play
        ])
        .run(tauri::generate_context!())
        .expect("error while running EV Nova");
}
