//! A plug-in's picture for the library: one of its own ships, one the game doesn't have, picked at
//! random (the owner, 2026-12-01: "a random ship that isn't normally in it"), made small
//! (docs/plugin-format.md section 6). Its other graphics are the fallback.
//!
//! In order, the first that reads and isn't blank:
//! 1. its ships, those the game doesn't have first and then those it changes, each group shuffled
//!    by a seed (the download's SHA-256, so the same download always gets the same ship). In each
//!    group, the first ship with a shipyard picture (`PICT` 5000 + ship − 128), else the first with
//!    a sprite of its own, its first frame (frame 0 points north): its `shän`'s base image, as
//!    `rlëD`, `rlë8`, or a `PICT` sheet with its mask;
//! 2. a planet or station: a stellar `spïn`'s sprite (1000 to 2047), then any stellar `rlëD` or
//!    `rlë8` (2000 to 3047);
//! 3. an outfit's picture in the outfitter (`PICT` 6000 + outfit − 128), outfits it adds first;
//! 4. a ship's target picture (`PICT` 3000 + ship − 128), in the same order as 1.
//!
//! A graphic counts only if the plug-in has it and it isn't byte for byte the game's.
//!
//! EV's and EV Override's plug-ins ([`pick_classic`]) keep their sprites as `PICT` sheets that a
//! `spïn` points to, with reserved `spïn` IDs (the EV Override Bible): 128 to 191 for ships, 300 to
//! 363 for planets and stations. Their ships come first in the same way; then planets, then outfit
//! pictures (`PICT` 6000 and up). There are no target pictures.

use evfiles::graphics::{self, Image};
use evfiles::plugin::Game;
use evfiles::{OsType, Resource, sha256_hex};
use std::collections::{BTreeMap, BTreeSet, HashMap};

/// A picture's longest side, in pixels: bigger graphics are made smaller, smaller ones stay as
/// they are.
pub const MAX_SIDE: usize = 128;

/// Smaller than this on a side (once its transparent edges are cut off), a graphic is no picture:
/// some plug-ins hold 1×1 placeholders.
const MIN_SIDE: usize = 16;

pub struct Picture {
    /// `shipyard`, `ship`, `planet`, `outfit` or `target`.
    pub of: &'static str,
    /// The resource it came from, such as `PICT 5282`.
    pub from: String,
    pub image: Image,
}

/// The game's own resources: each type and ID's SHA-256.
pub type Base = HashMap<(OsType, i16), String>;

fn kind(s: &str) -> OsType {
    OsType::parse(s).expect("a four-character type")
}

/// `resources` in load order (a later one with the same type and ID wins); `base` the game's own,
/// or `None` to count every graphic as the plug-in's; `seed` shuffles its ships.
pub fn pick<'a>(
    resources: impl IntoIterator<Item = &'a Resource>,
    base: Option<&Base>,
    seed: &str,
) -> Option<Picture> {
    let res: BTreeMap<(OsType, i16), &Resource> =
        resources.into_iter().map(|r| ((r.kind, r.id), r)).collect();
    let p = Picker { res, base };
    let (pict, ship, shan, spin, outf) = (
        kind("PICT"),
        kind("shïp"),
        kind("shän"),
        kind("spïn"),
        kind("oütf"),
    );

    // Its ships, by their shïp or shän, or a shipyard picture of its own: those the game doesn't
    // have first, then those it changes, each group in an order the seed shuffles.
    let mut ships: BTreeSet<i16> = p
        .ids(ship)
        .chain(p.ids(shan))
        .filter(|&id| id >= 128)
        .collect();
    ships.extend(
        p.ids(pict)
            .filter(|id| (5000..=5767).contains(id))
            .filter(|&id| p.own(pict, id).is_some())
            .map(|id| id - 5000 + 128),
    );
    let shuffled = |ids: Vec<i16>| {
        let mut keyed: Vec<(String, i16)> = ids
            .into_iter()
            .map(|id| (sha256_hex(format!("{seed}:{id}").as_bytes()), id))
            .collect();
        keyed.sort();
        keyed.into_iter().map(|(_, id)| id)
    };
    let (added, changed): (Vec<i16>, Vec<i16>) =
        ships.into_iter().partition(|&id| !p.in_base(ship, id));
    let (added, changed): (Vec<i16>, Vec<i16>) =
        (shuffled(added).collect(), shuffled(changed).collect());
    let ships: Vec<i16> = added.iter().chain(&changed).copied().collect();
    let mut outfits: BTreeSet<i16> = p.ids(outf).filter(|&id| id >= 128).collect();
    outfits.extend(
        p.ids(pict)
            .filter(|id| (6000..=6767).contains(id))
            .map(|id| id - 6000 + 128),
    );
    let outfits = p.added_first(outf, outfits);

    let offset = |base: i32, id: i16| i16::try_from(base + id as i32 - 128).ok();
    // Each group of ships: their shipyard pictures first, then their sprites.
    let shipyard = |s: i16| p.picture("shipyard", pict, offset(5000, s)?);
    let sprite = |s: i16| {
        let d = &p.res.get(&(shan, s))?.data;
        p.sprite("ship", word(d, 0)?, word(d, 2)?, word(d, 6)?, word(d, 8)?)
    };
    [&added, &changed]
        .into_iter()
        .find_map(|group| {
            group
                .iter()
                .find_map(|&s| shipyard(s))
                .or_else(|| group.iter().find_map(|&s| sprite(s)))
        })
        .or_else(|| {
            p.ids(spin)
                .filter(|id| (1000..=2047).contains(id))
                .find_map(|s| {
                    let d = &p.res.get(&(spin, s))?.data;
                    p.sprite("planet", word(d, 0)?, word(d, 2)?, word(d, 4)?, word(d, 6)?)
                })
        })
        .or_else(|| {
            let ids: BTreeSet<i16> = p
                .ids(kind("rlëD"))
                .chain(p.ids(kind("rlë8")))
                .filter(|id| (2000..=3047).contains(id))
                .collect();
            ids.into_iter()
                .find_map(|id| p.sprite("planet", id, 0, 0, 0))
        })
        .or_else(|| {
            outfits
                .iter()
                .find_map(|&o| p.picture("outfit", pict, offset(6000, o)?))
        })
        .or_else(|| {
            ships
                .iter()
                .find_map(|&s| p.picture("target", pict, offset(3000, s)?))
        })
}

/// Ships the seed shuffles: those the game doesn't have first (`added`), then the others.
fn shuffled_ships(p: &Picker, ships: BTreeSet<i16>, seed: &str) -> (Vec<i16>, Vec<i16>) {
    let shuffled = |ids: Vec<i16>| {
        let mut keyed: Vec<(String, i16)> = ids
            .into_iter()
            .map(|id| (sha256_hex(format!("{seed}:{id}").as_bytes()), id))
            .collect();
        keyed.sort();
        keyed.into_iter().map(|(_, id)| id).collect::<Vec<i16>>()
    };
    let (added, changed): (Vec<i16>, Vec<i16>) = ships
        .into_iter()
        .partition(|&id| !p.in_base(kind("shïp"), id));
    (shuffled(added), shuffled(changed))
}

/// An EV or EV Override plug-in's picture (the module's notes). `base` is the game EVN-Native plays
/// it with (*EV Classic for Nova* or *EV Override for Nova*), whose ship IDs are the original's.
pub fn pick_classic<'a>(
    _game: Game,
    resources: impl IntoIterator<Item = &'a Resource>,
    base: Option<&Base>,
    seed: &str,
) -> Option<Picture> {
    let res: BTreeMap<(OsType, i16), &Resource> =
        resources.into_iter().map(|r| ((r.kind, r.id), r)).collect();
    let p = Picker { res, base };
    let (pict, ship, spin) = (kind("PICT"), kind("shïp"), kind("spïn"));
    let mut ships: BTreeSet<i16> = p
        .ids(ship)
        .filter(|&id| id >= 128)
        .chain(p.ids(spin).filter(|id| (128..=191).contains(id)))
        .collect();
    ships.extend(
        p.ids(pict)
            .filter(|id| (5000..=5063).contains(id))
            .filter(|&id| p.own(pict, id).is_some())
            .map(|id| id - 5000 + 128),
    );
    let (added, changed) = shuffled_ships(&p, ships, seed);
    let from_spin = |of: &'static str, s: i16| {
        let d = &p.res.get(&(spin, s))?.data;
        p.sprite(of, word(d, 0)?, word(d, 2)?, word(d, 4)?, word(d, 6)?)
    };
    let shipyard = |s: i16| p.picture("shipyard", pict, 5000 + s - 128);
    [&added, &changed]
        .into_iter()
        .find_map(|group| {
            group
                .iter()
                .find_map(|&s| shipyard(s))
                .or_else(|| group.iter().find_map(|&s| from_spin("ship", s)))
        })
        .or_else(|| {
            p.ids(spin)
                .filter(|id| (300..=363).contains(id))
                .find_map(|s| from_spin("planet", s))
        })
        .or_else(|| {
            p.ids(pict)
                .filter(|&id| (6000..=6399).contains(&id) && id != 6100)
                .find_map(|id| p.picture("outfit", pict, id))
        })
}

fn word(d: &[u8], at: usize) -> Option<i16> {
    Some(i16::from_be_bytes(d.get(at..at + 2)?.try_into().ok()?))
}

struct Picker<'a> {
    res: BTreeMap<(OsType, i16), &'a Resource>,
    base: Option<&'a Base>,
}

impl Picker<'_> {
    fn ids(&self, k: OsType) -> impl Iterator<Item = i16> + '_ {
        self.res
            .keys()
            .filter(move |(t, _)| *t == k)
            .map(|&(_, id)| id)
    }

    fn in_base(&self, k: OsType, id: i16) -> bool {
        self.base.is_some_and(|b| b.contains_key(&(k, id)))
    }

    /// The plug-in's resource, if it has one that isn't the game's own.
    fn own(&self, k: OsType, id: i16) -> Option<&Resource> {
        let r = *self.res.get(&(k, id))?;
        match self.base.and_then(|b| b.get(&(k, id))) {
            Some(sha) if *sha == sha256_hex(&r.data) => None,
            _ => Some(r),
        }
    }

    /// The IDs the game doesn't have first, then the others, each in order.
    fn added_first(&self, k: OsType, ids: BTreeSet<i16>) -> Vec<i16> {
        let (mut added, other): (Vec<i16>, Vec<i16>) =
            ids.into_iter().partition(|&id| !self.in_base(k, id));
        added.extend(other);
        added
    }

    fn picture(&self, of: &'static str, k: OsType, id: i16) -> Option<Picture> {
        let r = self.own(k, id)?;
        finish(of, r, graphics::pict(&r.data).ok()?)
    }

    /// A sprite's first frame, as the game finds it: an `rlëD`, else an `rlë8`, else a `PICT` sheet
    /// of `w` × `h` frames with its mask. The plug-in's own only.
    fn sprite(&self, of: &'static str, id: i16, mask: i16, w: i16, h: i16) -> Option<Picture> {
        for k in [kind("rlëD"), kind("rlë8")] {
            if self.res.contains_key(&(k, id)) {
                let r = self.own(k, id)?;
                return finish(of, r, graphics::sprite_frame(&r.data).ok()?);
            }
        }
        let pict = kind("PICT");
        let r = self.own(pict, id)?;
        let sheet = graphics::pict(&r.data).ok()?;
        let (w, h) = (w.max(0) as usize, h.max(0) as usize);
        let frame = if w > 0 && h > 0 {
            sheet.crop(0, 0, w, h)
        } else {
            sheet
        };
        let frame = match self.res.get(&(pict, mask)) {
            Some(m) => frame.masked(&graphics::pict(&m.data).ok()?.crop(
                0,
                0,
                frame.width,
                frame.height,
            )),
            None => frame,
        };
        finish(of, r, frame)
    }
}

fn finish(of: &'static str, r: &Resource, img: Image) -> Option<Picture> {
    let img = img.trim();
    if img.width < MIN_SIDE || img.height < MIN_SIDE || img.colours(2) < 2 {
        return None;
    }
    Some(Picture {
        of,
        from: format!("{} {}", r.kind.text(), r.id),
        image: img.fit(MAX_SIDE),
    })
}
