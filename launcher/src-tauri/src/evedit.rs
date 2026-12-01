//! evedit.net from the launcher (site/design/spec.md, "Submitting a plug-in"): the launcher's own
//! key, the requests it signs with it, and what players and the owner do with them:
//! - *Review plug-ins not yet published*: waiting plug-ins fetched, made into `.evn` as for a
//!   plug-in a player brings (convert.rs), tried in the game, and voted on.
//! - The owner's tools, for a key of the owner's nickname: the service answers `owner: true`.
//! - The key: shown (the owner's first one is `OWNER_KEY` in site/api/wrangler.toml), saved as
//!   `evedit-key.json` (the site's and EV Edit's format), replaced by a saved one, or linked with
//!   one so both send as one nickname.
//!
//! A key is Ed25519. A signed request carries Evedit-Key (the public key, base64url), Evedit-Time,
//! Evedit-Nonce and Evedit-Signature over "evedit-v1\nMETHOD\npath\ntime\nnonce\nsha256hex(body)".
//! The launcher sends no Origin header: the service lets votes and waiting files go only to a
//! request without one.
//!
//! For trying it against site/api/dev.mjs: EVEDIT_API (the service), EVEDIT_FILES (files.evedit.net),
//! EVEDIT_SITE (evedit.net), EVEDIT_DEV_IP (sent as X-Dev-IP, the pretend network dev.mjs goes by)
//! and EVEDIT_KEY (a key file to use instead of the launcher's own).

use crate::convert;
use crate::editions;
use crate::setup::{hex, Env};
use base64::engine::general_purpose::URL_SAFE_NO_PAD as B64U;
use base64::Engine;
use ed25519_dalek::{Signer, SigningKey, Verifier, VerifyingKey};
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

const API: &str = "https://api.evedit.net";
const FILES: &str = "https://files.evedit.net";
const SITE: &str = "https://evedit.net";

// --- settings ------------------------------------------------------------------------------------

/// `<data>/evedit.json`: the plug-ins screen's option, and other addresses (for testing).
#[derive(Serialize, Deserialize, Default, Clone)]
pub struct Settings {
    /// *Review plug-ins not yet published* (off until the player turns it on)
    #[serde(default)]
    pub review: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub api: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub files: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub site: Option<String>,
}

fn settings_path(app: &dyn Env) -> Result<PathBuf, String> {
    Ok(app.data_dir()?.join("evedit.json"))
}

pub fn settings(app: &dyn Env) -> Settings {
    settings_path(app).ok().and_then(|p| fs::read_to_string(p).ok()).and_then(|t| serde_json::from_str(&t).ok()).unwrap_or_default()
}

fn save_settings(app: &dyn Env, s: &Settings) -> Result<(), String> {
    let p = settings_path(app)?;
    fs::create_dir_all(p.parent().unwrap()).map_err(|e| e.to_string())?;
    fs::write(p, serde_json::to_string_pretty(s).unwrap() + "\n").map_err(|e| e.to_string())
}

fn base(env_name: &str, setting: Option<String>, default: &str) -> String {
    std::env::var(env_name).ok().filter(|s| !s.is_empty()).or(setting).unwrap_or_else(|| default.to_string()).trim_end_matches('/').to_string()
}

pub fn api_base(app: &dyn Env) -> String {
    base("EVEDIT_API", settings(app).api, API)
}

pub fn files_base(app: &dyn Env) -> String {
    base("EVEDIT_FILES", settings(app).files, FILES)
}

pub fn site_base(app: &dyn Env) -> String {
    base("EVEDIT_SITE", settings(app).site, SITE)
}

// --- the key ---------------------------------------------------------------------------------------

pub struct Key {
    signing: SigningKey,
    /// the public key, base64url (43 characters)
    pub public: String,
    pub nickname: Option<String>,
}

/// `evedit-key.json`, as the site's *Save your key* writes it and EV Edit reads it.
#[derive(Serialize, Deserialize)]
struct KeyFile {
    format: u32,
    kind: String,
    #[serde(default)]
    nickname: Option<String>,
    public: String,
    private: String,
    #[serde(default)]
    note: Option<String>,
}

/// PKCS #8 for an Ed25519 key (RFC 8410): what WebCrypto exports, around the 32-byte seed.
const PKCS8_PREFIX: [u8; 16] = [0x30, 0x2e, 0x02, 0x01, 0x00, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20];

fn seed_from_pkcs8(der: &[u8]) -> Option<[u8; 32]> {
    // the seed is the OCTET STRING inside the privateKey OCTET STRING, after the Ed25519 OID; a
    // version 2 file (with the public key after it) has a longer outer length, so look for the
    // pattern rather than the whole prefix
    let oid = [0x06, 0x03, 0x2b, 0x65, 0x70];
    let at = der.windows(oid.len()).position(|w| w == oid)? + oid.len();
    let rest = &der[at..];
    let k = rest.windows(4).position(|w| w == [0x04, 0x22, 0x04, 0x20])? + 4;
    rest.get(k..k + 32)?.try_into().ok()
}

fn pkcs8(seed: &[u8; 32]) -> Vec<u8> {
    let mut v = PKCS8_PREFIX.to_vec();
    v.extend_from_slice(seed);
    v
}

impl Key {
    fn new() -> Result<Key, String> {
        let mut seed = [0u8; 32];
        getrandom::getrandom(&mut seed).map_err(|e| e.to_string())?;
        Ok(Key::from_seed(&seed, None))
    }

    fn from_seed(seed: &[u8; 32], nickname: Option<String>) -> Key {
        let signing = SigningKey::from_bytes(seed);
        let public = B64U.encode(signing.verifying_key().as_bytes());
        Key { signing, public, nickname }
    }

    /// Reads an `evedit-key.json` (or anything with `public` and a PKCS #8 `private`, as
    /// dev.mjs writes them); the private key must match the public one.
    pub fn parse(text: &str) -> Result<Key, String> {
        const NOT: &str = "That isn't an evedit.net key file.";
        let v: Value = serde_json::from_str(text).map_err(|_| NOT)?;
        if v.get("kind").is_some_and(|k| k != "evedit-key") {
            return Err(NOT.into());
        }
        let public = v["public"].as_str().ok_or(NOT)?;
        let der = B64U.decode(v["private"].as_str().ok_or(NOT)?.trim_end_matches('=')).map_err(|_| NOT)?;
        let seed = seed_from_pkcs8(&der).ok_or(NOT)?;
        let k = Key::from_seed(&seed, v["nickname"].as_str().map(str::to_string));
        if k.public != public {
            return Err(NOT.into());
        }
        Ok(k)
    }

    pub fn file_text(&self) -> String {
        let f = KeyFile {
            format: 1,
            kind: "evedit-key".into(),
            nickname: self.nickname.clone(),
            public: self.public.clone(),
            private: B64U.encode(pkcs8(&self.signing.to_bytes())),
            note: Some("Your evedit.net key. Anyone with this file can send plug-ins as you: keep it private.".into()),
        };
        serde_json::to_string_pretty(&f).unwrap() + "\n"
    }

    pub fn sign(&self, text: &str) -> String {
        B64U.encode(self.signing.sign(text.as_bytes()).to_bytes())
    }
}

/// Checks a signature (for the tests, and the link proof's own check before it's sent).
pub fn verify(public: &str, text: &str, sig: &str) -> bool {
    let (Ok(p), Ok(s)) = (B64U.decode(public), B64U.decode(sig)) else { return false };
    let (Ok(p), Ok(s)): (Result<[u8; 32], _>, Result<[u8; 64], _>) = (p.try_into(), s.try_into()) else { return false };
    let Ok(vk) = VerifyingKey::from_bytes(&p) else { return false };
    vk.verify(text.as_bytes(), &ed25519_dalek::Signature::from_bytes(&s)).is_ok()
}

pub fn key_path(app: &dyn Env) -> Result<PathBuf, String> {
    if let Some(p) = std::env::var_os("EVEDIT_KEY").filter(|p| !p.is_empty()) {
        return Ok(PathBuf::from(p));
    }
    Ok(app.data_dir()?.join("evedit-key.json"))
}

/// The launcher's key, made the first time it's needed.
pub fn key(app: &dyn Env) -> Result<Key, String> {
    let p = key_path(app)?;
    if let Ok(t) = fs::read_to_string(&p) {
        return Key::parse(&t).map_err(|e| format!("{}: {e}", p.display()));
    }
    let k = Key::new()?;
    write_key(&p, &k)?;
    Ok(k)
}

fn write_key(p: &Path, k: &Key) -> Result<(), String> {
    if let Some(d) = p.parent() {
        fs::create_dir_all(d).map_err(|e| e.to_string())?;
    }
    let tmp = p.with_extension("json.part");
    {
        let mut opts = fs::OpenOptions::new();
        opts.write(true).create(true).truncate(true);
        #[cfg(unix)]
        std::os::unix::fs::OpenOptionsExt::mode(&mut opts, 0o600);
        let mut f = opts.open(&tmp).map_err(|e| format!("{}: {e}", tmp.display()))?;
        f.write_all(k.file_text().as_bytes()).map_err(|e| e.to_string())?;
    }
    fs::rename(&tmp, p).map_err(|e| e.to_string())
}

/// Keeps the nickname the service answers with in the key file, so it shows before the service
/// answers next time.
fn remember_nickname(app: &dyn Env, k: &mut Key, nickname: Option<&str>) {
    if k.nickname.as_deref() != nickname {
        k.nickname = nickname.map(str::to_string);
        if let Ok(p) = key_path(app) {
            let _ = write_key(&p, k);
        }
    }
}

// --- signed requests -------------------------------------------------------------------------------

fn agent() -> ureq::Agent {
    ureq::AgentBuilder::new()
        .timeout_connect(Duration::from_secs(10))
        .timeout_read(Duration::from_secs(60))
        .user_agent(concat!("EV Nova launcher/", env!("CARGO_PKG_VERSION")))
        .build()
}

fn sha256_hex(d: &[u8]) -> String {
    hex(&Sha256::digest(d))
}

fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

/// Words for the player from the service's answer: its `error`, as a sentence.
fn refusal(status: u16, body: &str) -> String {
    let err = serde_json::from_str::<Value>(body).ok().and_then(|v| v["error"].as_str().map(str::to_string));
    match err {
        Some(e) if !e.is_empty() => {
            let mut c = e.chars();
            let first = c.next().unwrap().to_uppercase().collect::<String>();
            let s = first + c.as_str();
            if s.ends_with(['.', '!', '?']) {
                s
            } else {
                s + "."
            }
        }
        _ => format!("evedit.net's service answered {status}."),
    }
}

/// One signed request; answers the response, or the player-facing reason it was refused.
fn send(app: &dyn Env, k: &Key, method: &str, path: &str, body: Option<&[u8]>) -> Result<ureq::Response, String> {
    if !path.starts_with("/v1/") || path.contains("..") || path.contains('?') {
        return Err(format!("Not a service path: {path}"));
    }
    let hash = sha256_hex(body.unwrap_or(b""));
    let mut nonce = [0u8; 16];
    getrandom::getrandom(&mut nonce).map_err(|e| e.to_string())?;
    let nonce = B64U.encode(nonce);
    let time = now().to_string();
    let sig = k.sign(&["evedit-v1", method, path, &time, &nonce, &hash].join("\n"));
    let url = api_base(app) + path;
    let mut req = agent()
        .request(method, &url)
        .set("Evedit-Key", &k.public)
        .set("Evedit-Time", &time)
        .set("Evedit-Nonce", &nonce)
        .set("Evedit-Signature", &sig);
    if let Ok(ip) = std::env::var("EVEDIT_DEV_IP") {
        if !ip.is_empty() {
            req = req.set("X-Dev-IP", &ip);
        }
    }
    let r = match body {
        Some(b) => req.set("Content-Type", "application/json").send_bytes(b),
        None => req.call(),
    };
    match r {
        Ok(resp) => Ok(resp),
        Err(ureq::Error::Status(code, resp)) => Err(refusal(code, &resp.into_string().unwrap_or_default())),
        Err(e) => {
            app.log(&format!("{method} {url}: {e}"));
            Err("evedit.net's service didn't answer. Try again in a while.".into())
        }
    }
}

fn call_with(app: &dyn Env, k: &Key, method: &str, path: &str, body: Option<&Value>) -> Result<Value, String> {
    let bytes = body.map(|b| serde_json::to_vec(b).unwrap());
    let resp = send(app, k, method, path, bytes.as_deref())?;
    let text = resp.into_string().map_err(|e| e.to_string())?;
    serde_json::from_str(&text).map_err(|_| "evedit.net's service sent something that isn't JSON.".into())
}

/// A signed JSON request with the launcher's key.
pub fn call(app: &dyn Env, method: &str, path: &str, body: Option<&Value>) -> Result<Value, String> {
    let method = method.to_uppercase();
    if !["GET", "POST", "DELETE"].contains(&method.as_str()) {
        return Err(format!("Not a request the launcher sends: {method}"));
    }
    let k = key(app)?;
    let empty = json!({});
    call_with(app, &k, &method, path, if method == "POST" { Some(body.unwrap_or(&empty)) } else { None })
}

/// Who the launcher's key is: its nickname, whether it's the owner's, and what it has sent.
pub fn whoami(app: &dyn Env) -> Result<Value, String> {
    let mut k = key(app)?;
    let v = call_with(app, &k, "GET", "/v1/submissions", None)?;
    remember_nickname(app, &mut k, v["nickname"].as_str());
    Ok(v)
}

/// An unsigned GET, for the published lists.
pub fn get_text(url: &str) -> Result<String, String> {
    match agent().get(url).timeout(Duration::from_secs(15)).call() {
        Ok(r) => r.into_string().map_err(|e| e.to_string()),
        Err(ureq::Error::Status(code, _)) => Err(format!("{url}: {code}")),
        Err(e) => Err(format!("{url}: {e}")),
    }
}

/// Streams a response into a file, answering its size and SHA-256.
fn save_response(resp: ureq::Response, dest: &Path, most: u64) -> Result<(u64, String), String> {
    if let Some(d) = dest.parent() {
        fs::create_dir_all(d).map_err(|e| e.to_string())?;
    }
    let part = dest.with_extension("part");
    let mut out = fs::File::create(&part).map_err(|e| format!("{}: {e}", part.display()))?;
    let mut r = resp.into_reader().take(most + 1);
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 16];
    let mut got = 0u64;
    loop {
        let n = r.read(&mut buf).map_err(|e| e.to_string())?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
        out.write_all(&buf[..n]).map_err(|e| e.to_string())?;
        got += n as u64;
    }
    drop(out);
    if got > most {
        let _ = fs::remove_file(&part);
        return Err("The file is bigger than it should be.".into());
    }
    fs::rename(&part, dest).map_err(|e| e.to_string())?;
    Ok((got, hex(&h.finalize())))
}

/// Downloads an unsigned URL into dest, keeping it only when its size and SHA-256 match.
pub fn download(url: &str, dest: &Path, size: u64, sha256: &str) -> Result<(), String> {
    let resp = match agent().get(url).call() {
        Ok(r) => r,
        Err(ureq::Error::Status(code, _)) => return Err(format!("{url}: {code}")),
        Err(e) => return Err(format!("{url}: {e}")),
    };
    let (got, sha) = save_response(resp, dest, size.max(1))?;
    if got != size || sha != sha256 {
        let _ = fs::remove_file(dest);
        return Err(format!("{url}: not the expected file ({got} bytes, SHA-256 {sha})"));
    }
    Ok(())
}

// --- the key, for the player -----------------------------------------------------------------------

#[derive(Serialize)]
pub struct KeyInfo {
    pub public: String,
    pub nickname: Option<String>,
    /// where it's kept
    pub file: String,
    pub api: String,
    pub review: bool,
}

pub fn key_info(app: &dyn Env) -> Result<KeyInfo, String> {
    let k = key(app)?;
    Ok(KeyInfo { public: k.public.clone(), nickname: k.nickname.clone(), file: key_path(app)?.to_string_lossy().into_owned(), api: api_base(app), review: settings(app).review })
}

pub fn set_review(app: &dyn Env, on: bool) -> Result<(), String> {
    let mut s = settings(app);
    s.review = on;
    save_settings(app, &s)
}

/// Saves the launcher's key as an `evedit-key.json` where the player chose.
pub fn save_key_to(app: &dyn Env, path: &Path) -> Result<(), String> {
    write_key(path, &key(app)?)
}

/// Uses a saved key from now on. The launcher's old key is kept beside it, in case.
pub fn use_key_file(app: &dyn Env, path: &Path) -> Result<KeyInfo, String> {
    let new = Key::parse(&fs::read_to_string(path).map_err(|e| format!("{}: {e}", path.display()))?)?;
    let p = key_path(app)?;
    if let Ok(old) = key(app) {
        if old.public == new.public {
            return key_info(app);
        }
        let aside = p.with_file_name(format!("evedit-key-{}.json", &old.public[..8]));
        write_key(&aside, &old)?;
        app.log(&format!("the launcher's old key is kept in {}", aside.display()));
    }
    write_key(&p, &new)?;
    let _ = whoami(app);
    key_info(app)
}

/// Links a saved key and the launcher's, so both send as one nickname (POST /v1/keys). The key
/// that has a nickname signs the request; the other signs the proof, "evedit-link\nold\nnew".
pub fn link_key_file(app: &dyn Env, path: &Path) -> Result<Value, String> {
    let other = Key::parse(&fs::read_to_string(path).map_err(|e| format!("{}: {e}", path.display()))?)?;
    let mine = key(app)?;
    if other.public == mine.public {
        return Err("That's the launcher's own key.".into());
    }
    let nick_of = |k: &Key| -> Result<Option<String>, String> { Ok(call_with(app, k, "GET", "/v1/submissions", None)?["nickname"].as_str().map(str::to_string)) };
    let (has, new) = match (nick_of(&mine)?, nick_of(&other)?) {
        (Some(a), Some(b)) if a.to_lowercase() != b.to_lowercase() => {
            return Err(format!("The launcher's key sends as {a} and that one as {b}: a key can have only one nickname."))
        }
        (Some(_), Some(_)) => return Err("Both keys already send as the same nickname.".into()),
        (Some(_), None) => (&mine, &other),
        (None, Some(_)) => (&other, &mine),
        (None, None) => return Err("Neither key has a nickname yet. Send a plug-in with one of them, or ask for a key on evedit.net, then link them.".into()),
    };
    let text = format!("evedit-link\n{}\n{}", has.public, new.public);
    let proof = new.sign(&text);
    if !verify(&new.public, &text, &proof) {
        return Err("The key file's private and public keys don't match.".into());
    }
    let v = call_with(app, has, "POST", "/v1/keys", Some(&json!({ "key": new.public, "proof": proof })))?;
    let _ = whoami(app);
    Ok(v)
}

// --- waiting plug-ins ------------------------------------------------------------------------------

fn pending_dir(app: &dyn Env, id: &str) -> Result<PathBuf, String> {
    if id.len() != 32 || !id.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err("Not a submission.".into());
    }
    Ok(app.data_dir()?.join("pending").join(id))
}

/// The edition a submission's game plays in: EV Nova's own, or the TC's by name, else the
/// edition being played.
pub fn edition_for(game: &str, current: &str) -> String {
    match game {
        "EV Nova" => "EV Nova".into(),
        "EV Override" => "EV Override".into(),
        "Escape Velocity" => "EV Classic".into(),
        _ => current.to_string(),
    }
}

/// The name a waiting plug-in has in the Plugins folder while it's tried.
fn tried_name(name: &str) -> String {
    let safe: String = name.chars().map(|c| if c.is_control() || "/\\:*?\"<>|".contains(c) { '_' } else { c }).collect();
    format!("{} (waiting).evn", safe.trim().trim_end_matches('.'))
}

#[derive(Serialize, Deserialize, Clone)]
pub struct Tried {
    pub id: String,
    pub name: String,
    pub edition: String,
    /// its file in the edition's Plugins folder
    pub file: String,
}

fn tried_path(app: &dyn Env) -> Result<PathBuf, String> {
    Ok(app.data_dir()?.join("pending").join("tried.json"))
}

pub fn tried(app: &dyn Env) -> Vec<Tried> {
    tried_path(app).ok().and_then(|p| fs::read_to_string(p).ok()).and_then(|t| serde_json::from_str(&t).ok()).unwrap_or_default()
}

fn save_tried(app: &dyn Env, list: &[Tried]) -> Result<(), String> {
    let p = tried_path(app)?;
    fs::create_dir_all(p.parent().unwrap()).map_err(|e| e.to_string())?;
    fs::write(p, serde_json::to_string_pretty(list).unwrap()).map_err(|e| e.to_string())
}

/// What's saved of a waiting plug-in once it's been fetched: its submission as the service showed
/// it, the converted file's name, and the report.
#[derive(Serialize, Deserialize, Clone)]
pub struct Fetched {
    pub id: String,
    pub submission: Value,
    pub original: String,
    pub sha256: String,
    pub evn: Option<String>,
    pub report: Option<convert::Report>,
    pub error: Option<String>,
}

pub fn fetched(app: &dyn Env, id: &str) -> Option<Fetched> {
    let p = pending_dir(app, id).ok()?.join("fetched.json");
    serde_json::from_str(&fs::read_to_string(p).ok()?).ok()
}

/// Fills in what it changes and overlaps, against the edition it's played in.
fn compare_for(app: &dyn Env, f: &mut Fetched, current: &str, game_dir: Option<&Path>) {
    let Some(report) = f.report.as_mut() else { return };
    let Some(evn) = f.evn.as_ref() else { return };
    let Ok(dir) = pending_dir(app, &f.id) else { return };
    let ed = edition_for(f.submission["game"].as_str().unwrap_or(""), current);
    let keys = convert::plugin_keys(&dir.join(evn));
    let skip = tried(app).into_iter().find(|t| t.id == f.id).map(|t| t.file);
    let chosen: Vec<String> = editions::plugins(&ed).into_iter().filter(|p| p.on).map(|p| p.name).collect();
    convert::compare(report, &keys, game_dir, &editions::edition_dir(&ed).join("Plugins"), &chosen, skip.as_deref());
}

/// Downloads a waiting plug-in (GET /v1/pending/<id>/file, which the service notes, so the key
/// may vote), makes it into an `.evn`, and says what it changes and overlaps.
pub fn fetch_pending(app: &dyn Env, submission: &Value, current: &str, game_dir: Option<&Path>) -> Result<Fetched, String> {
    let id = submission["id"].as_str().ok_or("Not a submission.")?;
    let dir = pending_dir(app, id)?;
    let file = submission["file"]["name"].as_str().unwrap_or("plug-in");
    let size = submission["file"]["size"].as_u64().unwrap_or(100 << 20);
    let safe: String = file.chars().map(|c| if c.is_control() || "/\\:*?\"<>|".contains(c) { '_' } else { c }).collect();
    let original = format!("original-{}", safe.trim_start_matches('.'));
    let k = key(app)?;
    let resp = send(app, &k, "GET", &format!("/v1/pending/{id}/file"), None)?;
    let (got, sha) = save_response(resp, &dir.join(&original), size)?;
    if let Some(want) = submission["sha256"].as_str() {
        if want != sha || got != size {
            let _ = fs::remove_file(dir.join(&original));
            return Err(format!("The file that came isn't the one sent ({got} bytes, SHA-256 {sha})."));
        }
    }
    let data = fs::read(dir.join(&original)).map_err(|e| e.to_string())?;
    let about = convert::About {
        name: submission["name"].as_str().unwrap_or("").to_string(),
        version: submission["version"].as_str().map(str::to_string),
        author: submission["by"].as_str().or(submission["nickname"].as_str()).map(str::to_string),
        game: submission["game"].as_str().unwrap_or("EV Nova").to_string(),
        category: submission["category"].as_str().unwrap_or("Plugins").to_string(),
    };
    let mut f = Fetched { id: id.to_string(), submission: submission.clone(), original, sha256: sha.clone(), evn: None, report: None, error: None };
    match convert::make(file, &data, &sha, &about) {
        Ok(m) => {
            let name = "converted.evn".to_string();
            fs::write(dir.join(&name), &m.evn).map_err(|e| e.to_string())?;
            f.evn = Some(name);
            f.report = Some(m.report);
        }
        Err(e) => f.error = Some(e),
    }
    compare_for(app, &mut f, current, game_dir);
    fs::write(dir.join("fetched.json"), serde_json::to_string_pretty(&f).unwrap()).map_err(|e| e.to_string())?;
    Ok(f)
}

/// The saved report, compared again (the player's plug-ins may have changed since).
pub fn pending_report(app: &dyn Env, id: &str, current: &str, game_dir: Option<&Path>) -> Option<Fetched> {
    let mut f = fetched(app, id)?;
    compare_for(app, &mut f, current, game_dir);
    Some(f)
}

/// Puts a fetched plug-in in its edition's Plugins folder, chosen, to play it; or takes it out.
pub fn try_pending(app: &dyn Env, id: &str, on: bool, current: &str) -> Result<Vec<Tried>, String> {
    let mut list = tried(app);
    if let Some(i) = list.iter().position(|t| t.id == id) {
        let t = list.remove(i);
        let _ = editions::set_plugin(&t.edition, &t.file, false);
        let p = editions::edition_dir(&t.edition).join("Plugins").join(&t.file);
        if p.exists() {
            fs::remove_file(&p).map_err(|e| format!("{}: {e}", p.display()))?;
        }
    }
    if on {
        let f = fetched(app, id).ok_or("Download it first.")?;
        let evn = f.evn.as_ref().ok_or_else(|| f.error.clone().unwrap_or_else(|| "It couldn't be made into a plug-in the game loads.".into()))?;
        let name = f.submission["name"].as_str().unwrap_or("Waiting plug-in");
        let ed = edition_for(f.submission["game"].as_str().unwrap_or(""), current);
        let dir = editions::edition_dir(&ed).join("Plugins");
        fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
        let file = tried_name(name);
        fs::copy(pending_dir(app, id)?.join(evn), dir.join(&file)).map_err(|e| e.to_string())?;
        editions::set_plugin(&ed, &file, true)?;
        list.push(Tried { id: id.to_string(), name: name.to_string(), edition: ed, file });
    }
    save_tried(app, &list)?;
    Ok(list)
}

/// Forgets a waiting plug-in: out of the Plugins folder, and its downloaded files gone.
pub fn forget_pending(app: &dyn Env, id: &str, current: &str) -> Result<(), String> {
    try_pending(app, id, false, current)?;
    let dir = pending_dir(app, id)?;
    if dir.exists() {
        fs::remove_dir_all(&dir).map_err(|e| e.to_string())?;
    }
    Ok(())
}

/// The waiting list, with what this launcher has fetched and is trying.
pub fn pending(app: &dyn Env) -> Result<Value, String> {
    let mut v = call(app, "GET", "/v1/pending", None)?;
    let tried = tried(app);
    if let Some(items) = v["items"].as_array_mut() {
        for it in items {
            let id = it["id"].as_str().unwrap_or("").to_string();
            let here = fetched(app, &id);
            it["local"] = json!({
                "fetched": here.is_some(),
                "converted": here.as_ref().is_some_and(|f| f.evn.is_some()),
                "tried": tried.iter().find(|t| t.id == id).map(|t| json!({ "edition": t.edition, "file": t.file })),
            });
        }
    }
    // tried, but not waiting any more (published, rejected or taken back): still in the Plugins
    // folder, which the player decides about (a pilot may need it)
    let ids: Vec<String> = v["items"].as_array().into_iter().flatten().filter_map(|i| i["id"].as_str().map(str::to_string)).collect();
    v["gone"] = json!(tried.iter().filter(|t| !ids.contains(&t.id)).collect::<Vec<_>>());
    v["now"] = json!(now());
    Ok(v)
}

/// A vote: thumbs up, or down with a note for the author.
pub fn vote(app: &dyn Env, id: &str, up: bool, note: &str) -> Result<Value, String> {
    pending_dir(app, id)?;
    if !up && note.trim().is_empty() {
        return Err("Say what's wrong, for the author.".into());
    }
    let body = if up { json!({ "up": true }) } else { json!({ "up": false, "note": note }) };
    call(app, "POST", &format!("/v1/pending/{id}/vote"), Some(&body))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn key_file_round_trip_and_signature() {
        let k = Key::new().unwrap();
        let back = Key::parse(&k.file_text()).unwrap();
        assert_eq!(back.public, k.public);
        let s = back.sign("evedit-v1\nGET\n/v1/pending\n1\nn\nh");
        assert!(verify(&k.public, "evedit-v1\nGET\n/v1/pending\n1\nn\nh", &s));
        assert!(!verify(&k.public, "something else", &s));
        assert_eq!(k.public.len(), 43);
    }

    #[test]
    fn reads_webcrypto_pkcs8() {
        // RFC 8032 test 1's seed, as WebCrypto exports it
        let seed: [u8; 32] = [
            0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60, 0xba, 0x84, 0x4a, 0xf4, 0x92, 0xec, 0x2c, 0xc4, 0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32, 0x69, 0x19, 0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60,
        ];
        let text = json!({ "public": "11qYAYKxCrfVS_7TyWQHOg7hcvPapiMlrwIaaPcHURo", "private": B64U.encode(pkcs8(&seed)) }).to_string();
        let k = Key::parse(&text).unwrap();
        assert_eq!(k.public, "11qYAYKxCrfVS_7TyWQHOg7hcvPapiMlrwIaaPcHURo");
        assert!(Key::parse(&json!({ "public": "AAAA", "private": B64U.encode(pkcs8(&seed)) }).to_string()).is_err());
    }

    #[test]
    fn refusals_read_as_sentences() {
        assert_eq!(refusal(403, r#"{"error":"you can’t vote on your own"}"#), "You can’t vote on your own.");
        assert_eq!(refusal(500, "oops"), "evedit.net's service answered 500.");
    }
}

// --- the window's one command ----------------------------------------------------------------------

/// Everything the window asks of evedit.net and the Archive, by name, so the window
/// (`evedit` in main.rs) and the terminal (`--invoke`) run the same code. `current` is the
/// edition being played; `game_dir` the EV Nova folder, for what a plug-in changes.
pub fn dispatch(app: &dyn Env, cmd: &str, args: &Value, current: &str, game_dir: Option<&Path>) -> Result<Value, String> {
    let s = |k: &str| -> Result<String, String> { args[k].as_str().map(str::to_string).ok_or(format!("{cmd}: no {k}")) };
    let b = |k: &str| args[k].as_bool().unwrap_or(false);
    match cmd {
        "key_info" => Ok(val(&key_info(app)?)),
        "whoami" => whoami(app),
        "set_review" => set_review(app, b("on")).map(|_| json!({ "review": b("on") })),
        "key_save" => {
            let p = s("path")?;
            save_key_to(app, Path::new(&p)).map(|_| json!({ "saved": p }))
        }
        "key_use" => Ok(val(&use_key_file(app, Path::new(&s("path")?))?)),
        "key_link" => link_key_file(app, Path::new(&s("path")?)),
        "call" => call(app, &s("method")?, &s("path")?, args.get("body").filter(|b| !b.is_null())),
        "pending" => pending(app),
        "pending_fetch" => Ok(val(&fetch_pending(app, &args["submission"], current, game_dir)?)),
        "pending_report" => Ok(pending_report(app, &s("id")?, current, game_dir).map(|f| val(&f)).unwrap_or(Value::Null)),
        "pending_try" => Ok(val(&try_pending(app, &s("id")?, b("on"), current)?)),
        "pending_forget" => {
            let id = s("id")?;
            forget_pending(app, &id, current).map(|_| json!({ "forgotten": id }))
        }
        "vote" => vote(app, &s("id")?, b("up"), args["note"].as_str().unwrap_or("")),
        "archive" => crate::archive::list(app, b("refresh"), current),
        "archive_install" => crate::archive::install(app, &s("id")?, current),
        "archive_remove" => crate::archive::remove(app, &s("id")?),
        _ => Err(format!("No such request: {cmd}")),
    }
}

fn val<T: Serialize>(t: &T) -> Value {
    serde_json::to_value(t).unwrap_or(Value::Null)
}
