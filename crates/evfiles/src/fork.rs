//! The classic Mac resource fork (docs/plugin-format.md section 3; Inside Macintosh: More Macintosh
//! Toolbox, chapter 1). Everything is big-endian.

use crate::bytes::{be16, be32, four, slice, u8_at};
use crate::resource::{OsType, Resource, ResourceFile};
use crate::{Result, bad};

/// Where [`write`] puts the data area. The first 256 bytes are the header and space the system
/// once reserved, as ResEdit and the Resource Manager wrote them.
const DATA_START: usize = 256;

/// Whether the bytes start like a resource fork: a header whose offsets and lengths fit the file.
pub fn looks_like_fork(d: &[u8]) -> bool {
    if d.len() < 16 + 30 {
        return false;
    }
    let (doff, moff, dlen, mlen) = (
        be32(d, 0).unwrap() as u64,
        be32(d, 4).unwrap() as u64,
        be32(d, 8).unwrap() as u64,
        be32(d, 12).unwrap() as u64,
    );
    let len = d.len() as u64;
    doff >= 16 && moff >= 16 && mlen >= 30 && doff + dlen <= len && moff + mlen <= len
}

pub fn read(d: &[u8]) -> Result<ResourceFile> {
    if d.len() < 16 {
        return bad(format!("resource fork too short ({} bytes)", d.len()));
    }
    let data_off = be32(d, 0)? as usize;
    let map_off = be32(d, 4)? as usize;
    let data_len = be32(d, 8)? as usize;
    let map_len = be32(d, 12)? as usize;
    let data = slice(d, data_off, data_len)?;
    let map = slice(d, map_off, map_len)?;
    let attributes = be16(map, 22)?;
    let type_list = be16(map, 24)? as usize;
    let name_list = be16(map, 26)? as usize;
    let type_count = (be16(map, type_list)? as i16 as i32 + 1).max(0) as usize;

    let mut rf = ResourceFile {
        resources: Vec::new(),
        attributes,
    };
    for t in 0..type_count {
        let at = type_list + 2 + 8 * t;
        let kind = OsType(four(map, at)?);
        let n = be16(map, at + 4)? as usize + 1;
        let refs = type_list + be16(map, at + 6)? as usize;
        for r in 0..n {
            let ra = refs + 12 * r;
            let id = be16(map, ra)? as i16;
            let name_off = be16(map, ra + 2)?;
            let attr = u8_at(map, ra + 4)?;
            let off = (be32(map, ra + 4)? & 0x00FF_FFFF) as usize;
            let name = if name_off == 0xFFFF {
                Vec::new()
            } else {
                let at = name_list + name_off as usize;
                let len = u8_at(map, at)? as usize;
                slice(map, at + 1, len)?.to_vec()
            };
            let size = be32(data, off)? as usize;
            rf.resources.push(Resource {
                kind,
                id,
                name,
                attributes: attr,
                data: slice(data, off + 4, size)?.to_vec(),
            });
        }
    }
    Ok(rf)
}

pub fn write(rf: &ResourceFile) -> Result<Vec<u8>> {
    let groups = rf.grouped();
    let ordered: Vec<&Resource> = groups.iter().flat_map(|(_, v)| v.iter().copied()).collect();

    let mut data = Vec::new();
    let mut data_offsets = Vec::with_capacity(ordered.len());
    for r in &ordered {
        if data.len() > 0x00FF_FFFF {
            return bad("resource fork data over 16 MB: offsets don't fit in 24 bits");
        }
        data_offsets.push(data.len() as u32);
        data.extend_from_slice(&(r.data.len() as u32).to_be_bytes());
        data.extend_from_slice(&r.data);
    }

    let mut names = Vec::new();
    let mut name_offsets = Vec::with_capacity(ordered.len());
    for r in &ordered {
        if r.name.is_empty() {
            name_offsets.push(0xFFFFu16);
        } else {
            if names.len() > 0xFFFE {
                return bad("resource fork name list over 64 KB");
            }
            name_offsets.push(names.len() as u16);
            let len = r.name.len().min(255);
            names.push(len as u8);
            names.extend_from_slice(&r.name[..len]);
        }
    }

    let type_list = 28usize;
    let refs_start = 2 + 8 * groups.len();
    let name_list = type_list + refs_start + 12 * ordered.len();
    if name_list > 0xFFFF {
        return bad("resource fork map too large");
    }
    let map_len = name_list + names.len();
    let map_off = DATA_START + data.len();
    let header = [
        (DATA_START as u32).to_be_bytes(),
        (map_off as u32).to_be_bytes(),
        (data.len() as u32).to_be_bytes(),
        (map_len as u32).to_be_bytes(),
    ]
    .concat();

    let mut out = Vec::with_capacity(map_off + map_len);
    out.extend_from_slice(&header);
    out.resize(DATA_START, 0);
    out.extend_from_slice(&data);
    out.extend_from_slice(&header);
    out.extend_from_slice(&[0; 6]); // handle, file reference
    out.extend_from_slice(&rf.attributes.to_be_bytes());
    out.extend_from_slice(&(type_list as u16).to_be_bytes());
    out.extend_from_slice(&(name_list as u16).to_be_bytes());
    out.extend_from_slice(&((groups.len() as i32 - 1) as i16).to_be_bytes());
    let mut refs = refs_start;
    for (kind, v) in &groups {
        out.extend_from_slice(&kind.0);
        out.extend_from_slice(&((v.len() - 1) as u16).to_be_bytes());
        out.extend_from_slice(&(refs as u16).to_be_bytes());
        refs += 12 * v.len();
    }
    for (i, r) in ordered.iter().enumerate() {
        out.extend_from_slice(&r.id.to_be_bytes());
        out.extend_from_slice(&name_offsets[i].to_be_bytes());
        let off = data_offsets[i];
        out.extend_from_slice(&[r.attributes, (off >> 16) as u8, (off >> 8) as u8, off as u8]);
        out.extend_from_slice(&[0; 4]);
    }
    out.extend_from_slice(&names);
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn round_trip_keeps_attributes_and_names() {
        let pict = OsType::parse("PICT").unwrap();
        let snd = OsType::parse("snd ").unwrap();
        let mut rf = ResourceFile {
            attributes: 0x0080,
            ..Default::default()
        };
        rf.resources
            .push(Resource::new(pict, 128, "Title", vec![9; 300]));
        rf.resources.push(Resource::new(snd, 200, "", vec![7; 5]));
        let mut purgeable = Resource::new(pict, 129, "Shïp pïcture", vec![]);
        purgeable.attributes = 0x20;
        rf.resources.push(purgeable);
        let bytes = write(&rf).unwrap();
        assert!(looks_like_fork(&bytes));
        let back = read(&bytes).unwrap();
        rf.compare(&back).unwrap();
        assert_eq!(back.attributes, 0x0080);
        assert_eq!(back.get(pict, 129).unwrap().attributes, 0x20);
        assert_eq!(back.get(pict, 129).unwrap().name_text(), "Shïp pïcture");
        assert_eq!(write(&back).unwrap(), bytes);
    }

    #[test]
    fn empty_fork() {
        let bytes = write(&ResourceFile::default()).unwrap();
        assert!(read(&bytes).unwrap().is_empty());
    }
}
