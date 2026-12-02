//! QuickTime movie files as the game can read them. A Mac movie could keep its movie (the `moov`
//! atom that says where its pictures and sound are) as a `moov` resource in its resource fork, with
//! only the media in the data fork. Off the Mac the fork is gone, and the file plays nothing. Such a
//! movie is flattened as QuickTime does it: the `moov` written after the data fork's atoms. Its
//! chunk offsets already count from the start of the data fork, so they stay as they are.
//!
//! A track's data reference can be an alias to another file on its maker's disk: a movie renamed
//! after it was saved still points at its old name. Those point at the movie itself instead, the
//! only file a player has (where the data isn't there after all, it didn't play anyway).

use crate::fork;

/// A movie flattened: the file, and whether data references to other files were pointed at it.
pub struct Flat {
    pub data: Vec<u8>,
    pub repointed: bool,
}

/// The movie with its resource fork's `moov` written into it, or `None` if the data fork has one
/// already, or the fork has none, or the atoms don't read.
pub fn flatten(data: &[u8], rsrc: &[u8]) -> Option<Flat> {
    let mut d = data.to_vec();
    let mut o = 0;
    while o + 8 <= d.len() {
        let size = u32::from_be_bytes(d[o..o + 4].try_into().ok()?) as usize;
        if &d[o + 4..o + 8] == b"moov" {
            return None;
        }
        let size = match size {
            // To the end of the file: what follows will be the `moov`, so it gets its size.
            0 => {
                let n = d.len() - o;
                d[o..o + 4].copy_from_slice(&u32::try_from(n).ok()?.to_be_bytes());
                n
            }
            1 => {
                let big = u64::from_be_bytes(d.get(o + 8..o + 16)?.try_into().ok()?);
                usize::try_from(big).ok()?
            }
            n if n < 8 => return None,
            n => n,
        };
        o = o.checked_add(size)?;
    }
    let rf = fork::read(rsrc).ok()?;
    let moov = rf
        .resources
        .iter()
        .filter(|r| r.kind.0 == *b"moov")
        .min_by_key(|r| r.id)?;
    let m = &moov.data;
    if m.len() < 8 || &m[4..8] != b"moov" || be32(m, 0)? as usize != m.len() {
        return None;
    }
    let mut repointed = false;
    let m = repoint(m, &mut repointed)?;
    d.extend_from_slice(&m);
    Some(Flat { data: d, repointed })
}

fn be32(d: &[u8], o: usize) -> Option<u32> {
    Some(u32::from_be_bytes(d.get(o..o + 4)?.try_into().ok()?))
}

/// The atoms with each data reference that is an alias to another file (`alis` without flag 1,
/// "this file") made one to the movie itself; the containers on the way take the new sizes.
fn repoint(b: &[u8], repointed: &mut bool) -> Option<Vec<u8>> {
    let mut out = Vec::with_capacity(b.len());
    let mut o = 0;
    while o + 8 <= b.len() {
        let size = be32(b, o)? as usize;
        if size < 8 || o + size > b.len() {
            return None;
        }
        let (kind, body) = (&b[o + 4..o + 8], &b[o + 8..o + size]);
        match kind {
            b"moov" | b"trak" | b"mdia" | b"minf" | b"dinf" => {
                let inner = repoint(body, repointed)?;
                out.extend_from_slice(&u32::try_from(8 + inner.len()).ok()?.to_be_bytes());
                out.extend_from_slice(kind);
                out.extend_from_slice(&inner);
            }
            b"dref" => {
                // version and flags, the count, then the entries
                let mut refs = body.get(..8)?.to_vec();
                let mut e = 8;
                while e + 8 <= body.len() {
                    let n = be32(body, e)? as usize;
                    if n < 12 || e + n > body.len() {
                        return None;
                    }
                    let self_ref = be32(body, e + 8)? & 1 != 0;
                    if &body[e + 4..e + 8] == b"alis" && !self_ref {
                        refs.extend_from_slice(&[0, 0, 0, 12, b'a', b'l', b'i', b's', 0, 0, 0, 1]);
                        *repointed = true;
                    } else {
                        refs.extend_from_slice(&body[e..e + n]);
                    }
                    e += n;
                }
                out.extend_from_slice(&u32::try_from(8 + refs.len()).ok()?.to_be_bytes());
                out.extend_from_slice(b"dref");
                out.extend_from_slice(&refs);
            }
            _ => out.extend_from_slice(&b[o..o + size]),
        }
        o += size;
    }
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{OsType, Resource, ResourceFile};

    fn atom(kind: &[u8; 4], body: &[u8]) -> Vec<u8> {
        let mut a = ((8 + body.len()) as u32).to_be_bytes().to_vec();
        a.extend_from_slice(kind);
        a.extend_from_slice(body);
        a
    }

    fn dref(entry: &[u8]) -> Vec<u8> {
        let mut b = vec![0, 0, 0, 0, 0, 0, 0, 1];
        b.extend_from_slice(entry);
        atom(b"dref", &b)
    }

    fn fork_with(moov: Vec<u8>) -> Vec<u8> {
        let mut rf = ResourceFile::default();
        rf.resources.push(Resource {
            kind: OsType(*b"moov"),
            id: 128,
            name: Vec::new(),
            attributes: 0,
            data: moov,
        });
        fork::write(&rf).unwrap()
    }

    #[test]
    fn movie_in_the_fork_is_written_into_the_file() {
        // the data fork: `wide`, then `mdat` running to the end (size 0)
        let mut data = atom(b"wide", &[]);
        data.extend_from_slice(&[0, 0, 0, 0, b'm', b'd', b'a', b't', 1, 2, 3, 4]);
        // a track whose pictures point at another file, and one whose sound is in this one
        let other = atom(b"alis", &[0, 0, 0, 0, 0xAA, 0xBB, 0xCC, 0xDD]);
        let own = atom(b"alis", &[0, 0, 0, 1]);
        let trak = |r: &[u8]| {
            atom(
                b"trak",
                &atom(b"mdia", &atom(b"minf", &atom(b"dinf", &dref(r)))),
            )
        };
        let mut body = trak(&other);
        body.extend(trak(&own));
        let moov = atom(b"moov", &body);
        let flat = flatten(&data, &fork_with(moov.clone())).unwrap();
        assert!(flat.repointed);
        // the `mdat` has its size now, and the `moov` follows it
        let mut sized = atom(b"wide", &[]);
        sized.extend(atom(b"mdat", &[1, 2, 3, 4]));
        assert_eq!(&flat.data[..20], &sized[..]);
        let mut want = trak(&own);
        want.extend(trak(&own));
        assert_eq!(&flat.data[20..], &atom(b"moov", &want)[..]);
        // a movie already flat, or with no `moov` in its fork, is left alone
        assert!(flatten(&flat.data, &fork_with(moov)).is_none());
        assert!(flatten(&data, &[]).is_none());
    }
}
