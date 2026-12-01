//! The saved index page of Ambrosia's add-on archive (as mirrored by Cythera Guides): one table row
//! per add-on, giving its file name, name, size, description, category, author, date, rating,
//! votes and downloads.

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

pub fn parse(html: &str) -> Vec<Entry> {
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
