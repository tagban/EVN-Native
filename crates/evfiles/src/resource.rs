//! Resources (docs/plugin-format.md section 1) and Mac files.

use crate::macroman;
use std::collections::BTreeMap;
use std::fmt;

/// A four-byte code: a resource type (`shïp`), or a Finder type or creator (`Npïf`, `Növä`).
/// Kept as the four Mac Roman bytes; converted to text only for display.
#[derive(Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord, Default)]
pub struct OsType(pub [u8; 4]);

impl OsType {
    /// From text such as `"shïp"`; `None` unless it's four Mac Roman characters.
    pub fn parse(s: &str) -> Option<OsType> {
        let b = macroman::encode(s)?;
        Some(OsType(b.try_into().ok()?))
    }

    pub fn text(&self) -> String {
        macroman::decode(&self.0)
    }
}

impl fmt::Display for OsType {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.text())
    }
}

impl fmt::Debug for OsType {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "'{}'", self.text())
    }
}

#[derive(Clone, PartialEq, Eq)]
pub struct Resource {
    pub kind: OsType,
    pub id: i16,
    /// Mac Roman bytes, up to 255.
    pub name: Vec<u8>,
    /// The resource fork's attribute byte (purgeable, locked...). `.rez` files don't keep it.
    pub attributes: u8,
    pub data: Vec<u8>,
}

impl Resource {
    pub fn new(kind: OsType, id: i16, name: &str, data: Vec<u8>) -> Resource {
        Resource {
            kind,
            id,
            name: macroman::encode_lossy(name),
            attributes: 0,
            data,
        }
    }

    pub fn name_text(&self) -> String {
        macroman::decode(&self.name)
    }
}

impl fmt::Debug for Resource {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(
            f,
            "{:?} {} {:?} ({} bytes)",
            self.kind,
            self.id,
            self.name_text(),
            self.data.len()
        )
    }
}

/// The resources of one file, in the order they were read or added. Writers group them by type,
/// types in the order they first appear, so reading a file and writing it back keeps its order.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ResourceFile {
    pub resources: Vec<Resource>,
    /// The resource fork map's file attributes. `.rez` files don't keep them.
    pub attributes: u16,
}

impl ResourceFile {
    pub fn is_empty(&self) -> bool {
        self.resources.is_empty()
    }

    pub fn len(&self) -> usize {
        self.resources.len()
    }

    pub fn get(&self, kind: OsType, id: i16) -> Option<&Resource> {
        self.resources.iter().find(|r| r.kind == kind && r.id == id)
    }

    /// The resources grouped by type, types in the order they first appear.
    pub fn grouped(&self) -> Vec<(OsType, Vec<&Resource>)> {
        let mut groups: Vec<(OsType, Vec<&Resource>)> = Vec::new();
        for r in &self.resources {
            match groups.iter_mut().find(|(k, _)| *k == r.kind) {
                Some((_, v)) => v.push(r),
                None => groups.push((r.kind, vec![r])),
            }
        }
        groups
    }

    pub fn count_by_type(&self) -> BTreeMap<OsType, usize> {
        let mut m = BTreeMap::new();
        for r in &self.resources {
            *m.entry(r.kind).or_insert(0) += 1;
        }
        m
    }

    /// Checks that `other` holds the same resources: the same types, IDs, names and data. Order and
    /// attributes don't count. Returns the first difference.
    pub fn compare(&self, other: &ResourceFile) -> std::result::Result<(), String> {
        let key = |r: &&Resource| (r.kind, r.id);
        let mut a: Vec<&Resource> = self.resources.iter().collect();
        let mut b: Vec<&Resource> = other.resources.iter().collect();
        a.sort_by_key(key);
        b.sort_by_key(key);
        if a.len() != b.len() {
            return Err(format!("{} resources, then {}", a.len(), b.len()));
        }
        for (x, y) in a.iter().zip(&b) {
            if (x.kind, x.id) != (y.kind, y.id) {
                return Err(format!(
                    "{:?} {} became {:?} {}",
                    x.kind, x.id, y.kind, y.id
                ));
            }
            if x.name != y.name {
                return Err(format!(
                    "{:?} {}: name {:?} became {:?}",
                    x.kind,
                    x.id,
                    x.name_text(),
                    y.name_text()
                ));
            }
            if x.data != y.data {
                return Err(format!(
                    "{:?} {}: data differs ({} bytes, then {})",
                    x.kind,
                    x.id,
                    x.data.len(),
                    y.data.len()
                ));
            }
        }
        Ok(())
    }

    /// A SHA-256 over the sorted resources (type, ID, name, data). Two files with the same digest
    /// hold the same resources.
    pub fn digest(&self) -> String {
        use sha2::{Digest, Sha256};
        let mut v: Vec<&Resource> = self.resources.iter().collect();
        v.sort_by_key(|r| (r.kind, r.id));
        let mut h = Sha256::new();
        for r in v {
            h.update(r.kind.0);
            h.update(r.id.to_be_bytes());
            h.update((r.name.len() as u32).to_be_bytes());
            h.update(&r.name);
            h.update((r.data.len() as u32).to_be_bytes());
            h.update(&r.data);
        }
        h.finalize().iter().map(|b| format!("{b:02x}")).collect()
    }
}

/// A file as a Mac keeps it: a name, Finder type and creator, and both forks.
#[derive(Clone, Default, PartialEq, Eq)]
pub struct MacFile {
    pub name: String,
    pub file_type: Option<OsType>,
    pub creator: Option<OsType>,
    pub data: Vec<u8>,
    pub rsrc: Vec<u8>,
}

impl MacFile {
    pub fn plain(name: impl Into<String>, data: Vec<u8>) -> MacFile {
        MacFile {
            name: name.into(),
            data,
            ..Default::default()
        }
    }
}

impl fmt::Debug for MacFile {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(
            f,
            "{:?} type {:?} creator {:?}, data {} bytes, rsrc {} bytes",
            self.name,
            self.file_type,
            self.creator,
            self.data.len(),
            self.rsrc.len()
        )
    }
}
