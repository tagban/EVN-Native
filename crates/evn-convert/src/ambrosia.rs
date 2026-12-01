//! The saved index pages of Ambrosia's add-on archive (as mirrored by Cythera Guides), giving each
//! add-on's file name, name, size, description, category, author, date, rating, votes and
//! downloads. EV Nova's page has one table row per add-on; EV Override's (`evo/old.html`) one block
//! per add-on.

use regex::Regex;
use std::collections::HashMap;

#[derive(Clone, Debug, Default)]
pub struct Entry {
    pub file: String,
    pub name: String,
    pub size: String,
    pub description: String,
    pub category: String,
    pub author: String,
    pub date: String,
    pub rating: Option<f64>,
    pub votes: Option<u32>,
    pub downloads: Option<u32>,
}

/// HTML text to plain text: `<br>` becomes a line break, other tags go, entities are decoded.
fn text(html: &str) -> String {
    let br = Regex::new(r"(?i)<br\s*/?>").unwrap();
    let tag = Regex::new(r"<[^>]*>").unwrap();
    let s = br.replace_all(html, "\n");
    let s = tag.replace_all(&s, "");
    decode_entities(&s).trim().to_string()
}

fn decode_entities(s: &str) -> String {
    let ent = Regex::new(r"&(#[0-9]+|#[xX][0-9a-fA-F]+|[a-zA-Z]+);").unwrap();
    ent.replace_all(s, |c: &regex::Captures| {
        let e = &c[1];
        let ch = if let Some(hex) = e.strip_prefix("#x").or_else(|| e.strip_prefix("#X")) {
            u32::from_str_radix(hex, 16).ok().and_then(char::from_u32)
        } else if let Some(dec) = e.strip_prefix('#') {
            dec.parse().ok().and_then(char::from_u32)
        } else {
            match e {
                "amp" => Some('&'),
                "lt" => Some('<'),
                "gt" => Some('>'),
                "quot" => Some('"'),
                "apos" => Some('\''),
                "nbsp" => Some('\u{a0}'),
                _ => None,
            }
        };
        ch.map(String::from).unwrap_or_else(|| c[0].to_string())
    })
    .into_owned()
}

/// Either page's entries.
pub fn parse(html: &str) -> Vec<Entry> {
    let mut entries = parse_rows(html);
    entries.extend(parse_blocks(html));
    entries
}

fn parse_rows(html: &str) -> Vec<Entry> {
    let row = Regex::new(
        r#"(?s)<a id="([^"]*)" href="[^"]*">(.*?)</a>\s*<small>\(([^)]*)\)</small>(?:<br>)?\s*(?:<div class="desc">(.*?)</div>)?\s*</td>\s*<td>(.*?)</td>\s*<td>(.*?)</td>\s*<td>(.*?)</td>\s*<td>(.*?)</td>\s*<td>(.*?)</td>\s*<td>(.*?)</td>"#,
    )
    .unwrap();
    row.captures_iter(html)
        .map(|c| {
            let g = |i: usize| c.get(i).map(|m| m.as_str()).unwrap_or("");
            Entry {
                file: decode_entities(g(1)),
                name: text(g(2)),
                size: text(g(3)),
                description: text(g(4)),
                category: text(g(5)),
                author: text(g(6)),
                date: text(g(7)),
                rating: text(g(8)).parse().ok(),
                votes: text(g(9)).parse().ok(),
                downloads: text(g(10)).parse().ok(),
            }
        })
        .collect()
}

/// The older page's blocks: `<h3>` name, then `<b>Category:</b> ...` and the rest, `ID` among
/// them, and the file as the link's text (`Cheats/2276_%20KICKING%20SHIP.sit.hqx`). Dates are
/// written as the table's are, year first.
fn parse_blocks(html: &str) -> Vec<Entry> {
    let block = Regex::new(r"(?s)<div><h3>(.*?)</h3>(.*?)</div>").unwrap();
    let field = |body: &str, name: &str| -> String {
        let re = Regex::new(&format!(r"(?s)<b>{name}:</b>(.*?)(?:\||<br>|$)")).unwrap();
        re.captures(body).map(|c| text(&c[1])).unwrap_or_default()
    };
    let link = Regex::new(r#"(?s)<b>Path:</b>\s*<a [^>]*>(.*?)</a>"#).unwrap();
    let desc = Regex::new(r"(?s)<b>Description:</b>(.*)$").unwrap();
    let date = Regex::new(r"^(\d\d)/(\d\d)/(\d{4})$").unwrap();
    block
        .captures_iter(html)
        .map(|c| {
            let body = &c[2];
            let file = link
                .captures(body)
                .map(|l| percent_decode(&text(&l[1])))
                .unwrap_or_default();
            let file = file.rsplit('/').next().unwrap_or("").to_string();
            let d = field(body, "Date");
            let rating = field(body, "Rating");
            Entry {
                file,
                name: without_archive_ext(&text(&c[1])),
                size: field(body, "Size"),
                description: desc.captures(body).map(|d| text(&d[1])).unwrap_or_default(),
                category: field(body, "Category"),
                author: field(body, "By"),
                date: date.replace(&d, "$3/$1/$2").into_owned(),
                rating: rating
                    .split_whitespace()
                    .next()
                    .and_then(|r| r.parse().ok()),
                votes: field(body, "Votes").parse().ok(),
                downloads: field(body, "Downloads").parse().ok(),
            }
        })
        .collect()
}

/// `%20` and the like back to bytes, read as UTF-8 (Latin-1 where that fails).
fn percent_decode(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%'
            && i + 2 < b.len()
            && let Ok(v) = u8::from_str_radix(&s[i + 1..i + 3], 16)
        {
            out.push(v);
            i += 3;
        } else {
            out.push(b[i]);
            i += 1;
        }
    }
    String::from_utf8(out.clone()).unwrap_or_else(|_| out.iter().map(|&c| c as char).collect())
}

/// The older page names an add-on by its file name ("KICKING SHIP.sit"); the name shown is that
/// without the archive's extensions.
fn without_archive_ext(name: &str) -> String {
    let exts = [
        ".hqx", ".bin", ".sit", ".sitx", ".sea", ".zip", ".cpt", ".dmg", ".smi",
    ];
    let mut s = name.trim().to_string();
    while let Some(e) = exts
        .iter()
        .find(|e| s.to_lowercase().ends_with(*e) && s.len() > e.len())
    {
        s.truncate(s.len() - e.len());
        s = s.trim_end().to_string();
    }
    s
}

/// The number an add-on's file name starts with (`1558_Desc_Fixer.zip` is 1558).
pub fn number(file_name: &str) -> Option<u32> {
    let digits: String = file_name
        .chars()
        .take_while(|c| c.is_ascii_digit())
        .collect();
    if digits.is_empty() || !file_name[digits.len()..].starts_with('_') {
        return None;
    }
    digits.parse().ok()
}

/// Entries by add-on number, and by file name for the few without one.
pub struct Index {
    by_number: HashMap<u32, Entry>,
    by_file: HashMap<String, Entry>,
}

impl Index {
    pub fn new(entries: Vec<Entry>) -> Index {
        let mut by_number = HashMap::new();
        let mut by_file = HashMap::new();
        for e in entries {
            if let Some(n) = number(&e.file) {
                by_number.entry(n).or_insert_with(|| e.clone());
            }
            by_file.insert(e.file.to_lowercase(), e);
        }
        Index { by_number, by_file }
    }

    pub fn empty() -> Index {
        Index::new(Vec::new())
    }

    pub fn len(&self) -> usize {
        self.by_file.len()
    }

    pub fn find(&self, file_name: &str) -> Option<&Entry> {
        number(file_name)
            .and_then(|n| self.by_number.get(&n))
            .or_else(|| self.by_file.get(&file_name.to_lowercase()))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn one_block() {
        let html = r#"<hr><div><h3> KICKING SHIP.sit</h3><b>Category:</b> Cheats<br><b>By:</b> Anonymous | <b>Date:</b> 08/12/2004 | <b>Size:</b> 32.00 kB | <b>Rating:</b> 3.25 out of 5.0 | <b>Votes:</b> 8 | <b>Downloads:</b> 1539 | <b>ID:</b> 2276<br><b>Path:</b> <a href="http://x/evo/Cheats/2276_%20KICKING%20SHIP.sit.hqx">Cheats/2276_%20KICKING%20SHIP.sit.hqx</a><br><b>Description:</b> Did you just start out &amp; wanna kick BUTT?</div><hr>"#;
        let e = parse(html);
        assert_eq!(e.len(), 1);
        assert_eq!(e[0].file, "2276_ KICKING SHIP.sit.hqx");
        assert_eq!(e[0].name, "KICKING SHIP");
        assert_eq!(e[0].category, "Cheats");
        assert_eq!(e[0].author, "Anonymous");
        assert_eq!(e[0].date, "2004/08/12");
        assert_eq!(e[0].size, "32.00 kB");
        assert_eq!(e[0].rating, Some(3.25));
        assert_eq!(e[0].votes, Some(8));
        assert_eq!(e[0].downloads, Some(1539));
        assert_eq!(
            e[0].description,
            "Did you just start out & wanna kick BUTT?"
        );
        assert_eq!(number(&e[0].file), Some(2276));
    }

    #[test]
    fn one_row() {
        let html = r##"<tr class=""><td><a href="x#1558_Desc_Fixer.zip"><small>#</small></a><a id="1558_Desc_Fixer.zip" href="http://x/Plugins/1558_Desc_Fixer.zip">Desc Fixer</a> <small>(123.00 B)</small><br><div class="desc">Fixes typos &amp; more.<br>Line two</div></td><td>Plugins</td><td>Anonymous</td><td>2003/11/10</td><td>3.00</td><td>2</td><td>2091</td></tr>"##;
        let e = parse(html);
        assert_eq!(e.len(), 1);
        assert_eq!(e[0].file, "1558_Desc_Fixer.zip");
        assert_eq!(e[0].name, "Desc Fixer");
        assert_eq!(e[0].description, "Fixes typos & more.\nLine two");
        assert_eq!(e[0].downloads, Some(2091));
        assert_eq!(number("1558_Desc_Fixer.zip"), Some(1558));
        assert_eq!(number("Banhammer.rez"), None);
        let idx = Index::new(e);
        assert_eq!(
            idx.find("1558_Desc_Fixer_renamed.zip").unwrap().name,
            "Desc Fixer"
        );
    }
}
