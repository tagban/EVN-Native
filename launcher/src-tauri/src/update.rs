//! The launcher's own updates: a new version is a GitHub release of tagban/EVN-Native. The window
//! asks for the latest release when it opens (GitHub at most every 12 hours; between times the last
//! answer, kept in the data folder) and when the player clicks "Check for updates". When that
//! release is newer than this launcher, the footer says so and opens its page, where the player
//! gets the new app. Nothing is installed behind the player's back.
//!
//! Drafts and pre-releases aren't "latest" on GitHub, so they're never offered. A release's tag is
//! its version ("v0.2.0" or "0.2.0"); its macOS download is the .zip asset whose name says "mac",
//! else its only .zip.
use serde::{Deserialize, Serialize};
use std::fs;
use std::path::Path;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

pub const REPO: &str = "tagban/EVN-Native";
const EVERY: u64 = 12 * 3600;

#[derive(Serialize, Deserialize, Clone, Default, Debug, PartialEq)]
pub struct Release {
    /// "0.2.0", from the tag
    pub version: String,
    pub name: String,
    /// the release's page on GitHub
    pub url: String,
    /// this platform's download, when the release has one
    pub download: String,
    pub published: String,
}

#[derive(Serialize, Deserialize, Default)]
struct Saved {
    checked: u64,
    latest: Option<Release>,
}

/// The numbers of a version: "v1.2.3", "1.2" and "1.2.3-beta" give [1, 2, 3], [1, 2] and [1, 2, 3].
pub fn numbers(v: &str) -> Option<Vec<u64>> {
    let v = v.trim().trim_start_matches(['v', 'V']);
    let core = v.split(['-', '+', ' ']).next()?;
    let n: Vec<u64> = core.split('.').map(|p| p.parse().ok()).collect::<Option<_>>()?;
    (!n.is_empty()).then_some(n)
}

/// Whether `latest` is a later version than `current` (1.2 and 1.2.0 are the same).
pub fn newer(latest: &str, current: &str) -> bool {
    let (Some(mut a), Some(mut b)) = (numbers(latest), numbers(current)) else { return false };
    let len = a.len().max(b.len());
    a.resize(len, 0);
    b.resize(len, 0);
    a > b
}

fn releases_page() -> String {
    format!("https://github.com/{REPO}/releases/")
}

/// Only addresses on this project's releases are kept or opened.
pub fn ours(url: &str) -> bool {
    url.starts_with(&releases_page())
}

/// GitHub's answer for the latest release, as a Release; None when it isn't usable.
pub fn from_github(j: &serde_json::Value) -> Option<Release> {
    let tag = j["tag_name"].as_str()?;
    numbers(tag)?;
    let url = j["html_url"].as_str()?;
    if !ours(url) || j["draft"].as_bool() == Some(true) || j["prerelease"].as_bool() == Some(true) {
        return None;
    }
    let word = if cfg!(target_os = "macos") { "mac" } else if cfg!(windows) { "windows" } else { "linux" };
    let assets: Vec<(String, String)> = j["assets"].as_array().map(|a| a.iter().filter_map(|x| {
        Some((x["name"].as_str()?.to_string(), x["browser_download_url"].as_str()?.to_string()))
    }).filter(|(_, u)| ours(u)).collect()).unwrap_or_default();
    let fits = |n: &str| {
        let n = n.to_lowercase();
        if cfg!(target_os = "macos") { n.ends_with(".zip") || n.ends_with(".dmg") } else if cfg!(windows) {
            n.ends_with(".exe") || n.ends_with(".msi") || n.ends_with(".zip")
        } else { n.ends_with(".appimage") || n.ends_with(".tar.gz") || n.ends_with(".deb") }
    };
    let mine: Vec<&(String, String)> = assets.iter().filter(|(n, _)| fits(n)).collect();
    let download = mine.iter().find(|(n, _)| n.to_lowercase().contains(word)).or_else(|| (mine.len() == 1).then(|| &mine[0]))
        .map(|(_, u)| u.clone()).unwrap_or_default();
    Some(Release {
        version: tag.trim_start_matches(['v', 'V']).to_string(),
        name: j["name"].as_str().filter(|s| !s.is_empty()).unwrap_or(tag).to_string(),
        url: url.to_string(),
        download,
        published: j["published_at"].as_str().unwrap_or("").to_string(),
    })
}

fn ask_github() -> Result<Option<Release>, String> {
    let url = format!("https://api.github.com/repos/{REPO}/releases/latest");
    match ureq::get(&url)
        .set("User-Agent", "EV-Nova-launcher")
        .set("Accept", "application/vnd.github+json")
        .timeout(Duration::from_secs(10))
        .call()
    {
        // no release yet
        Err(ureq::Error::Status(404, _)) => Ok(None),
        Err(e) => Err(e.to_string()),
        Ok(r) => {
            let j: serde_json::Value = r.into_json().map_err(|e| e.to_string())?;
            Ok(from_github(&j))
        }
    }
}

fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

/// The latest release, newer than `current`, or None. Asks GitHub when `force` or when the last
/// answer is 12 hours old. If GitHub can't be reached the last answer stands, except when `force`
/// (the player asked): then that's the error.
pub fn check(data: &Path, current: &str, force: bool) -> Result<Option<Release>, String> {
    let file = data.join("update.json");
    let mut saved: Saved = fs::read(&file).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or_default();
    if force || now().saturating_sub(saved.checked) >= EVERY {
        match ask_github() {
            Ok(latest) => {
                saved = Saved { checked: now(), latest };
                let _ = fs::create_dir_all(data);
                let _ = fs::write(&file, serde_json::to_vec_pretty(&saved).unwrap_or_default());
            }
            Err(e) if force => return Err(format!("GitHub couldn't be reached ({e})")),
            Err(_) => {}
        }
    }
    Ok(saved.latest.filter(|r| newer(&r.version, current)))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn versions() {
        assert_eq!(numbers("v0.2.10"), Some(vec![0, 2, 10]));
        assert_eq!(numbers("1.2.3-beta.1"), Some(vec![1, 2, 3]));
        assert_eq!(numbers("nightly"), None);
        assert!(newer("v0.2.0", "0.1.0"));
        assert!(newer("0.1.10", "0.1.9"));
        assert!(!newer("0.1", "0.1.0"));
        assert!(!newer("v0.1.0", "0.2.0"));
        assert!(!newer("junk", "0.1.0"));
    }

    #[test]
    fn reads_githubs_answer() {
        let page = format!("https://github.com/{REPO}/releases/tag/v0.2.0");
        let zip = format!("https://github.com/{REPO}/releases/download/v0.2.0/EV.Nova.zip");
        let j = json!({ "tag_name": "v0.2.0", "name": "EV Nova 0.2.0", "html_url": page, "draft": false,
                        "prerelease": false, "published_at": "2026-12-02T00:00:00Z",
                        "assets": [{ "name": "EV.Nova.zip", "browser_download_url": zip }] });
        let r = from_github(&j).unwrap();
        assert_eq!((r.version.as_str(), r.url.as_str()), ("0.2.0", page.as_str()));
        if cfg!(target_os = "macos") {
            assert_eq!(r.download, zip);
        }
        // never a pre-release, and never an address off this project's releases
        assert!(from_github(&json!({ "tag_name": "v0.3.0", "html_url": page, "prerelease": true })).is_none());
        assert!(from_github(&json!({ "tag_name": "v0.3.0", "html_url": "https://example.com/x" })).is_none());
        let elsewhere = json!({ "tag_name": "v0.2.0", "html_url": page,
                                "assets": [{ "name": "EV.Nova.zip", "browser_download_url": "https://example.com/EV.Nova.zip" }] });
        assert_eq!(from_github(&elsewhere).unwrap().download, "");
    }
}
