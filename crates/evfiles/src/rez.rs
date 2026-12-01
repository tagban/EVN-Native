//! Nova's Windows `.rez` files: Burgerlib's `BRGR` format (docs/plugin-format.md section 5).
//!
//! Mixed endianness: the root header, group header and entry table are little-endian; the map is
//! big-endian; resource data is as it was on the Mac.
//!
//! [`write`] lays files out as CE's own are: entries in map order, each resource's data once and in
//! that order, then the map. Reading one of CE's files and writing it back gives the same bytes.

use crate::bytes::{be16, be32, four, le32, slice};
use crate::resource::{OsType, Resource, ResourceFile};
use crate::{Result, bad};

pub const MAGIC: &[u8; 4] = b"BRGR";
const MAP_NAME: &[u8] = b"resource.map\0";
const NAME_FIELD: usize = 256;
const REF_SIZE: usize = 4 + 4 + 2 + NAME_FIELD;

pub fn is_rez(d: &[u8]) -> bool {
    d.starts_with(MAGIC)
}

pub fn read(d: &[u8]) -> Result<ResourceFile> {
    read_with(d, false).map(|(rf, _)| rf)
}

/// Reads a `.rez` some editor wrote slightly wrong, the way the game must have read it: a map
/// that runs past the size the entry table gives it, or a type whose resource-list offset is wrong
/// while its list sits right after the previous one (each record repeats its type, so a list found
/// that way is checked). Returns what it had to repair; nothing, for a well-formed file.
pub fn read_repairing(d: &[u8]) -> Result<(ResourceFile, Vec<String>)> {
    match read_with(d, false) {
        Ok(x) => Ok(x),
        Err(first) => read_with(d, true).map_err(|_| first),
    }
}

fn read_with(d: &[u8], repair: bool) -> Result<(ResourceFile, Vec<String>)> {
    let mut repairs = Vec::new();
    if !is_rez(d) {
        return bad("not a .rez file (no BRGR)");
    }
    let groups = le32(d, 4)?;
    let header_len = le32(d, 8)? as usize;
    if groups != 1 {
        return bad(format!(".rez with {groups} groups; Nova's have one"));
    }
    let _group_type = le32(d, 12)?;
    let base = le32(d, 16)? as usize;
    let count = le32(d, 20)? as usize;
    if count == 0 {
        return bad(".rez with no entries (not even its map)");
    }
    slice(
        d,
        24,
        count
            .checked_mul(12)
            .ok_or_else(|| crate::Error::Format("entry count overflows".into()))?,
    )?;
    let entry = |i: usize| -> Result<(usize, usize, u32)> {
        let at = 24 + 12 * i;
        Ok((
            le32(d, at)? as usize,
            le32(d, at + 4)? as usize,
            le32(d, at + 8)?,
        ))
    };

    // The map is the entry named "resource.map"; Burgerlib puts it last.
    let mut map_entry = count - 1;
    for i in (0..count).rev() {
        let (_, _, name_off) = entry(i)?;
        if name_off != 0 {
            let at = 12 + name_off as usize;
            if slice(d, at, MAP_NAME.len()).ok() == Some(MAP_NAME) {
                map_entry = i;
                break;
            }
        }
    }
    let (map_off, map_len, _) = entry(map_entry)?;
    let mut map = slice(d, map_off, map_len)?;
    if repair && map_off + map_len < d.len() {
        map = &d[map_off..];
        repairs.push(format!(
            "its map is given as {map_len} bytes but runs to the end of the file ({})",
            map.len()
        ));
    }
    let _ = header_len;

    let type_list = be32(map, 0)? as usize;
    let type_count = be32(map, 4)? as usize;
    let mut rf = ResourceFile::default();
    let mut next_list = type_list + 12 * type_count;
    for t in 0..type_count {
        let at = type_list + 12 * t;
        let kind = OsType(four(map, at)?);
        let mut list = be32(map, at + 4)? as usize;
        let n = be32(map, at + 8)? as usize;
        let list_ok = |l: usize| {
            slice(map, l, REF_SIZE * n).is_ok()
                && (0..n).all(|r| map[l + REF_SIZE * r + 4..][..4] == kind.0)
        };
        if repair && !list_ok(list) && list_ok(next_list) {
            repairs.push(format!(
                "{kind:?}'s resource list is given at {list}; it's at {next_list}"
            ));
            list = next_list;
        }
        next_list = list + REF_SIZE * n;
        for r in 0..n {
            let ra = list + REF_SIZE * r;
            let index = be32(map, ra)? as usize;
            let id = be16(map, ra + 8)? as i16;
            let name_field = slice(map, ra + 10, NAME_FIELD)?;
            let name_len = name_field
                .iter()
                .position(|&b| b == 0)
                .unwrap_or(255)
                .min(255);
            let i = index
                .checked_sub(base)
                .filter(|&i| i < count)
                .ok_or_else(|| {
                    crate::Error::Format(format!("{kind:?} {id}: entry {index} out of range"))
                })?;
            let (off, size, _) = entry(i)?;
            rf.resources.push(Resource {
                kind,
                id,
                name: name_field[..name_len].to_vec(),
                attributes: 0,
                data: slice(d, off, size)?.to_vec(),
            });
        }
    }
    Ok((rf, repairs))
}

pub fn write(rf: &ResourceFile) -> Vec<u8> {
    let groups = rf.grouped();
    let ordered: Vec<&Resource> = groups.iter().flat_map(|(_, v)| v.iter().copied()).collect();
    let n = ordered.len() + 1; // plus the map
    let header_len = 12 + 12 * n + MAP_NAME.len();
    let data_start = 12 + header_len;
    let data_len: usize = ordered.iter().map(|r| r.data.len()).sum();
    let map_len = 8 + 12 * groups.len() + REF_SIZE * ordered.len();

    let mut out = Vec::with_capacity(data_start + data_len + map_len);
    out.extend_from_slice(MAGIC);
    out.extend_from_slice(&1u32.to_le_bytes()); // groups
    out.extend_from_slice(&(header_len as u32).to_le_bytes());
    out.extend_from_slice(&1u32.to_le_bytes()); // group type
    out.extend_from_slice(&1u32.to_le_bytes()); // base index
    out.extend_from_slice(&(n as u32).to_le_bytes());
    let mut off = data_start;
    for r in &ordered {
        out.extend_from_slice(&(off as u32).to_le_bytes());
        out.extend_from_slice(&(r.data.len() as u32).to_le_bytes());
        out.extend_from_slice(&0u32.to_le_bytes());
        off += r.data.len();
    }
    out.extend_from_slice(&(off as u32).to_le_bytes());
    out.extend_from_slice(&(map_len as u32).to_le_bytes());
    out.extend_from_slice(&((12 * n + 12) as u32).to_le_bytes()); // name offset, from byte 12
    out.extend_from_slice(MAP_NAME);
    debug_assert_eq!(out.len(), data_start);
    for r in &ordered {
        out.extend_from_slice(&r.data);
    }

    // The map, big-endian.
    out.extend_from_slice(&8u32.to_be_bytes());
    out.extend_from_slice(&(groups.len() as u32).to_be_bytes());
    let mut list = 8 + 12 * groups.len();
    for (kind, v) in &groups {
        out.extend_from_slice(&kind.0);
        out.extend_from_slice(&(list as u32).to_be_bytes());
        out.extend_from_slice(&(v.len() as u32).to_be_bytes());
        list += REF_SIZE * v.len();
    }
    for (i, r) in ordered.iter().enumerate() {
        out.extend_from_slice(&((i + 1) as u32).to_be_bytes()); // entry number, base 1
        out.extend_from_slice(&r.kind.0);
        out.extend_from_slice(&r.id.to_be_bytes());
        let mut name = [0u8; NAME_FIELD];
        let len = r.name.len().min(255);
        name[..len].copy_from_slice(&r.name[..len]);
        out.extend_from_slice(&name);
    }
    out
}

/// A `.rez` name ends at its first zero byte, and a resource fork's name can hold zeros (some
/// editors left them in). Cuts each name there, so that writing a `.rez` and reading it back gives
/// the same names, and says which names changed.
pub fn fit_names(rf: &mut ResourceFile) -> Vec<String> {
    let mut changed = Vec::new();
    for r in &mut rf.resources {
        let keep = r
            .name
            .iter()
            .position(|&b| b == 0)
            .unwrap_or(r.name.len())
            .min(255);
        if keep < r.name.len() {
            let before = r.name_text();
            r.name.truncate(keep);
            changed.push(format!(
                "{:?} {}: name {before:?} cut to {:?} (a .rez name ends at a zero byte)",
                r.kind,
                r.id,
                r.name_text()
            ));
        }
    }
    changed
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_with_zero_bytes_fit() {
        let desc = OsType::parse("dësc").unwrap();
        let mut rf = ResourceFile::default();
        let mut r = Resource::new(desc, 128, "Vellos 34 dr", b"x".to_vec());
        r.name.extend_from_slice(b"\0\0");
        rf.resources.push(r);
        rf.resources
            .push(Resource::new(desc, 129, "fine", b"y".to_vec()));
        let changed = fit_names(&mut rf);
        assert_eq!(changed.len(), 1);
        assert_eq!(rf.resources[0].name, b"Vellos 34 dr");
        assert_eq!(read(&write(&rf)).unwrap(), rf);
    }

    fn sample() -> ResourceFile {
        let ship = OsType::parse("shïp").unwrap();
        let desc = OsType::parse("dësc").unwrap();
        ResourceFile {
            resources: vec![
                Resource::new(ship, 128, "Shuttle", vec![1; 1860]),
                Resource::new(desc, 13000, "", b"A small ship.\0".to_vec()),
                Resource::new(ship, 129, "Leviathan", vec![2; 1860]),
            ],
            attributes: 0,
        }
    }

    #[test]
    fn round_trip() {
        let rf = sample();
        let bytes = write(&rf);
        let back = read(&bytes).unwrap();
        rf.compare(&back).unwrap();
        // Grouped by type, in first-seen order.
        assert_eq!(back.resources[1].id, 129);
        assert_eq!(write(&back), bytes);
    }

    #[test]
    fn empty() {
        let bytes = write(&ResourceFile::default());
        assert!(read(&bytes).unwrap().is_empty());
    }

    #[test]
    fn repairs_a_short_map_size_and_a_wrong_list_offset() {
        let rf = sample();
        let good = write(&rf);
        // The map's entry says 8 bytes fewer than the map has (as some editors wrote).
        let mut short = good.clone();
        let n = 4;
        let at = 24 + 12 * (n - 1) + 4;
        let len = u32::from_le_bytes(short[at..at + 4].try_into().unwrap()) - 8;
        short[at..at + 4].copy_from_slice(&len.to_le_bytes());
        assert!(read(&short).is_err());
        let (back, repairs) = read_repairing(&short).unwrap();
        rf.compare(&back).unwrap();
        assert_eq!(repairs.len(), 1);
        // The second type's list offset is garbage; its list follows the first type's.
        let mut wrong = good.clone();
        let map = u32::from_le_bytes(good[24 + 12 * (n - 1)..][..4].try_into().unwrap()) as usize;
        wrong[map + 8 + 12 + 4..][..4].copy_from_slice(&9999u32.to_be_bytes());
        assert!(read(&wrong).is_err());
        let (back, repairs) = read_repairing(&wrong).unwrap();
        rf.compare(&back).unwrap();
        assert_eq!(repairs.len(), 1, "{repairs:?}");
        // A well-formed file needs nothing.
        assert!(read_repairing(&good).unwrap().1.is_empty());
    }

    #[test]
    fn truncated_is_an_error() {
        let bytes = write(&sample());
        for cut in [3, 20, 40, bytes.len() - 1] {
            assert!(read(&bytes[..cut]).is_err(), "cut at {cut}");
        }
    }
}
