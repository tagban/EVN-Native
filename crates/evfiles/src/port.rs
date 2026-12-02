//! EV and EV Override plug-ins ported onto the Nova engine, so they play with *EV Classic for
//! Nova* and *EV Override for Nova* (docs/plugin-format.md section 8).
//!
//! Each record is rewritten in Nova's layout (docs/plugin-types-nova.md) from EV Override's, as
//! its Bible gives it; EV's records are the same fields, fewer of them. How the fields and IDs map
//! onto Nova's was read off the two TCs, by comparing their records with the originals they were
//! made from. Where a TC's makers tuned a value by hand, the rule here gives the systematic one.
//!
//! A record that replaces one of the TC's starts from the TC's record, so it keeps what EV and EV
//! Override don't have (Nova's extra fields, colours, names it gives no strings for); a new record
//! starts from the values the TCs use. Names come from the plug-in's own strings (`STR#` lists and
//! `STR ` patches), as the original games took them. Sprites, `PICT` sheets with masks, become
//! `rlëD` with the same ID, so they take the place of the TC's own.

use crate::graphics::{self, Image};
use crate::macroman;
use crate::nova::DATA_TYPES;
use crate::plugin::Game;
use crate::resource::{OsType, Resource, ResourceFile};
use std::collections::{BTreeMap, BTreeSet, HashMap};

fn ty(s: &str) -> OsType {
    OsType::parse(s).expect("a resource type")
}

/// The TC's own data records, strings and sprites, read from its `Nova Files`.
#[derive(Default, Clone)]
pub struct Base {
    res: HashMap<(OsType, i16), Resource>,
    /// The TC's other sprite sheets (`PICT`, `rlë8`), by type and ID only.
    sheets: BTreeSet<(OsType, i16)>,
}

impl Base {
    pub fn add(&mut self, rf: &ResourceFile) {
        let keep: Vec<OsType> = DATA_TYPES
            .iter()
            .map(|(t, _)| ty(t))
            .chain([ty("STR#"), ty("rlëD")])
            .collect();
        for r in &rf.resources {
            if keep.contains(&r.kind) {
                self.res.insert((r.kind, r.id), r.clone());
            } else if r.kind == ty("PICT") || r.kind == ty("rlë8") {
                self.sheets.insert((r.kind, r.id));
            }
        }
    }

    pub fn len(&self) -> usize {
        self.res.len()
    }

    pub fn is_empty(&self) -> bool {
        self.res.is_empty()
    }

    fn get(&self, kind: OsType, id: i16) -> Option<&Resource> {
        self.res.get(&(kind, id))
    }
}

/// A ported plug-in: one file for each file it came in, in the same order, and what to know.
pub struct Ported {
    pub files: Vec<ResourceFile>,
    pub notes: Vec<String>,
}

/// Ports the files of one plug-in. Later files win where two hold the same type and ID, as when
/// the game loads them in order.
pub fn port(game: Game, files: &[ResourceFile], base: &Base) -> Ported {
    let mut all = HashMap::new();
    for rf in files {
        for r in &rf.resources {
            all.insert((r.kind, r.id), r);
        }
    }
    let mut cx = Cx::new(game, all, base);
    cx.plan_scans();
    let sprites = cx.sprites();
    let lists = cx.patch_lists(files);
    let mut out = Vec::new();
    for rf in files {
        let mut o = ResourceFile::default();
        for r in &rf.resources {
            for p in cx.port_one(r, &sprites) {
                o.resources.push(p);
            }
        }
        for (sheet, rled) in &sprites.made {
            if rf.get(ty("PICT"), *sheet).is_some() {
                o.resources.push(rled.clone());
            }
        }
        out.push(o);
    }
    // A status panel of the plug-in's own, with the layout EV and EV Override drew it with, where
    // the TC's `ïntf` would lay the bars and text out for its own, larger one.
    let panels = status_panels(files, &sprites);
    if !panels.is_empty()
        && cx.mine("ïntf", 128).is_none()
        && let Some(tc) = base.get(ty("ïntf"), 128)
    {
        let mut n = Nv(tc.data.clone());
        for (at, rect) in EV_PANEL {
            for (k, v) in rect.into_iter().enumerate() {
                n.set(at + 2 * k, v);
            }
        }
        // In each file with a panel: some plug-ins are a choice of panels, one to a file.
        for &(file, _) in &panels {
            out[file].resources.push(Resource {
                data: n.0.clone(),
                ..tc.clone()
            });
        }
        let sizes: BTreeSet<&str> = panels.iter().map(|(_, s)| s.as_str()).collect();
        cx.notes.push(format!(
            "ïntf 128 written for the plug-in's own status panel (PICT 128, {}): the radar, bars \
             and boxes where EV drew them, with no armor bar (EV had none), the TC's colours and \
             font",
            sizes.into_iter().collect::<Vec<_>>().join(", ")
        ));
    }
    // The TC's governments that now scan, with their new bit, where the plug-in has no record of
    // its own for them.
    let mut given = Vec::new();
    for (&g, &bit) in &cx.scan_bits {
        given.push(format!("{g} 0x{bit:04x}"));
        if cx.mine("gövt", g).is_some() {
            continue;
        }
        if let (Some(r), Some(o)) = (base.get(ty("gövt"), g), out.first_mut()) {
            let mut n = Nv(r.data.clone());
            n.setu(50, n.get(50) as u16 | bit);
            o.resources.push(Resource {
                data: n.0,
                ..r.clone()
            });
        }
    }
    if !given.is_empty() {
        cx.notes.push(format!(
            "gövt given a scan mask bit, for the missions that scan for them: {}",
            given.join(", ")
        ));
    }
    let renamed = cx.renamed(files);
    if !renamed.is_empty() {
        let ids: Vec<String> = renamed
            .iter()
            .map(|(_, r)| format!("{} {}", r.kind, r.id))
            .collect();
        cx.notes.push(format!(
            "the TC's records renamed by the plug-in's strings alone: {}",
            ids.join(", ")
        ));
    }
    for (file, r) in renamed {
        out[file].resources.push(r);
    }
    if !lists.is_empty() {
        let ids: Vec<String> = lists.iter().map(|(_, r)| r.id.to_string()).collect();
        cx.notes.push(format!(
            "string patches (STR ) written into the lists they change, as Nova has no patches: \
             STR# {}",
            ids.join(", ")
        ));
    }
    for (file, r) in lists {
        out[file].resources.push(r);
    }
    cx.notes.extend(missing_sprites(&mut out, base));
    cx.notes.extend(redraw_pictures(&mut out));
    // `.rez` ends a name at its first NUL, as the game reads it; some old editors left bytes past
    // one.
    let mut cut = Vec::new();
    for r in out.iter_mut().flat_map(|f| f.resources.iter_mut()) {
        if let Some(at) = r.name.iter().position(|&b| b == 0) {
            r.name.truncate(at);
            cut.push(format!("{} {}", r.kind, r.id));
        }
    }
    if !cut.is_empty() {
        cx.notes.push(format!(
            "names cut at a NUL byte, where the game ends them: {}",
            cut.join(", ")
        ));
    }
    let ids = |v: &[i16]| {
        v.iter()
            .map(|i| i.to_string())
            .collect::<Vec<_>>()
            .join(", ")
    };
    if !cx.decoys.is_empty() {
        cx.notes.push(format!(
            "decoys for missiles, which Nova's weapons can't be, made plain shots (their flag is \
             Nova's \"passes through shields\"): wëap {}",
            ids(&cx.decoys)
        ));
    }
    if !cx.unoffset.is_empty() {
        cx.notes.push(format!(
            "EV Override's \"ignores the ship's weapon offset\" left out (Nova has no offset, and \
             the flag is its \"can't be targeted by point defense\"): wëap {}",
            ids(&cx.unoffset)
        ));
    }
    if cx.folded > 0 {
        cx.notes.push(format!(
            "{} name lists and strings written into the records they name",
            cx.folded
        ));
    }
    if !cx.dropped.is_empty() {
        let list: Vec<String> = cx.dropped.iter().map(|(k, n)| format!("{k} {n}")).collect();
        cx.notes.push(format!(
            "left out, as Nova has no use for them: {}",
            list.join(", ")
        ));
    }
    Ported {
        files: out,
        notes: cx.notes,
    }
}

/// Where EV and EV Override drew the status panel's parts on their 144 × 480 panel (`PICT` 128), as
/// `ïntf` rects (top, left, bottom, right) at their offsets: radar, shield, armor, fuel, navigation,
/// weapon, target, cargo. The games had them built in; these were measured on 16 plug-ins' panels,
/// which all have the same rows. EV had no armor bar, and an empty rect hides Nova's.
const EV_PANEL: [(usize, [i16; 4]); 8] = [
    (8, [4, 5, 138, 139]),
    (24, [154, 59, 160, 134]),
    (36, [0, 0, 0, 0]),
    (48, [170, 59, 176, 134]),
    (64, [191, 5, 227, 139]),
    (72, [236, 5, 254, 139]),
    (80, [263, 5, 378, 139]),
    (88, [387, 5, 476, 139]),
];

/// The plug-in's own status panels: each file's `PICT` 128 of about 144 × 480 (makers' panels are a
/// few pixels either way), unless 128 is a sprite sheet. The file's index, and the panel's size.
fn status_panels(files: &[ResourceFile], sprites: &Sprites) -> Vec<(usize, String)> {
    if sprites.used.contains(&128) {
        return Vec::new();
    }
    let mut out = Vec::new();
    for (file, f) in files.iter().enumerate() {
        let Some(d) = f.get(ty("PICT"), 128).map(|r| &r.data) else {
            continue;
        };
        let [top, left, bottom, right] = [2, 4, 6, 8].map(|o| {
            d.get(o..o + 2)
                .map_or(0, |b| i16::from_be_bytes([b[0], b[1]]))
        });
        let (w, h) = (right.wrapping_sub(left), bottom.wrapping_sub(top));
        if (140..=160).contains(&w) && (478..=486).contains(&h) {
            out.push((file, format!("{w}×{h}")));
        }
    }
    out
}

/// Pictures the game can't draw as they are. One framed above or left of 0,0 crashes it, as
/// drawing programs often left a border's pixel there, and a QuickTime one it draws only through
/// QuickTime: those are drawn again as Nova's own are (`graphics::encode_pict`). A clip region
/// that runs past the picture's frame can crash it too (a title picture whose clip ran on below
/// it did, where the same clip cut to the frame didn't): those are cut to the frame, as Nova's
/// own pictures and the TCs' have them, and the picture is otherwise as it was. Returns the notes.
fn redraw_pictures(out: &mut [ResourceFile]) -> Vec<String> {
    let pict = ty("PICT");
    let (mut redrawn, mut clipped, mut unread) = (Vec::new(), Vec::new(), Vec::new());
    for r in out
        .iter_mut()
        .flat_map(|f| f.resources.iter_mut())
        .filter(|r| r.kind == pict)
    {
        let rect = |d: &[u8], o: usize| -> Option<[i16; 4]> {
            let b = d.get(o..o + 8)?;
            Some([0, 2, 4, 6].map(|k| i16::from_be_bytes([b[k], b[k + 1]])))
        };
        let Some(frame) = rect(&r.data, 2) else {
            continue;
        };
        let [top, left, ..] = frame;
        let framed = top < 0 || left < 0;
        let (img, layout) = match graphics::pict_layout(&r.data) {
            Ok(x) => x,
            Err(e) => {
                // QuickTime's opcodes (0x8200, 0x8201) start at an even offset.
                let maybe_qt = (10..r.data.len().saturating_sub(1))
                    .step_by(2)
                    .any(|i| r.data[i] == 0x82 && r.data[i + 1] <= 1);
                if framed || maybe_qt {
                    unread.push(format!("{} ({e})", r.id));
                }
                continue;
            }
        };
        if framed || layout.quicktime || layout.short_bands {
            let Some(d) = graphics::encode_pict(&img) else {
                unread.push(format!("{} ({}×{})", r.id, img.width, img.height));
                continue;
            };
            r.data = d;
            let mut why = Vec::new();
            if framed {
                why.push(format!("framed at {top},{left}"));
            }
            if layout.quicktime {
                why.push("QuickTime".to_string());
            }
            if layout.short_bands {
                why.push("in bands".to_string());
            }
            redrawn.push(format!("{} ({})", r.id, why.join(", ")));
            continue;
        }
        let mut cut = false;
        for &at in &layout.clips {
            let Some(c) = rect(&r.data, at) else {
                continue;
            };
            let i = [
                c[0].max(frame[0]),
                c[1].max(frame[1]),
                c[2].min(frame[2]),
                c[3].min(frame[3]),
            ];
            if i != c && i[0] < i[2] && i[1] < i[3] {
                for (k, v) in i.iter().enumerate() {
                    r.data[at + 2 * k..at + 2 * k + 2].copy_from_slice(&v.to_be_bytes());
                }
                cut = true;
            }
        }
        if cut {
            clipped.push(r.id.to_string());
        }
    }
    let mut notes = Vec::new();
    if !redrawn.is_empty() {
        notes.push(format!(
            "pictures drawn again as Nova's own are (32-bit, framed at 0,0), as the game can't \
             draw them as they were: PICT {}",
            redrawn.join(", ")
        ));
    }
    if !clipped.is_empty() {
        notes.push(format!(
            "pictures' clip regions cut to their frames, as Nova's own are, as the game can crash \
             on one that runs past it: PICT {}",
            clipped.join(", ")
        ));
    }
    if !unread.is_empty() {
        notes.push(format!(
            "pictures the game may not draw (framed above or left of 0,0, or QuickTime), kept as \
             they are as they couldn't be read: PICT {}",
            unread.join(", ")
        ));
    }
    notes
}

/// `spïn`s and `shän`s whose sprite sheets are in neither the plug-in nor the TC. Nova stops when
/// it draws one ("Error loading spïn resource from PICT", then an assertion in Sprite.c). A
/// plug-in's EV record may repeat the original game's sheets, which the TC turned into others,
/// name another plug-in's, or be junk in a slot nothing used. So one that says what the TC's own
/// record says stays as it is; one that would replace the TC's is left out, and the TC's stays;
/// one nothing uses is left out; the rest stay, with a note. Returns the notes.
fn missing_sprites(out: &mut [ResourceFile], base: &Base) -> Vec<String> {
    let (spin, shan) = (ty("spïn"), ty("shän"));
    let (pict, rled, rle8) = (ty("PICT"), ty("rlëD"), ty("rlë8"));
    let mut drop = BTreeSet::new();
    let (mut kept_tc, mut unused, mut risky) = (Vec::new(), Vec::new(), Vec::new());
    let (mut fits, mut fitted) = (BTreeMap::new(), Vec::new());
    {
        // The TC's sheets: its rlëDs and rlë8s, and the PICTs its own sprites use (its other PICTs
        // are pictures, such as an outfit's, which the game can't cut into frames).
        let mut have: BTreeSet<(OsType, i16)> = base
            .sheets
            .iter()
            .filter(|(k, _)| *k == rle8)
            .copied()
            .collect();
        have.extend(base.res.keys().filter(|(k, _)| *k == rled).copied());
        for ((k, _), r) in &base.res {
            if (*k == spin || *k == shan) && r.data.len() >= 4 {
                for at in [0, 2] {
                    let id = Ev(&r.data).w(at, -1);
                    if base.sheets.contains(&(pict, id)) {
                        have.insert((pict, id));
                    }
                }
            }
        }
        let mut latest: BTreeMap<(OsType, i16), &Resource> = BTreeMap::new();
        for r in out.iter().flat_map(|f| &f.resources) {
            if [pict, rled, rle8].contains(&r.kind) {
                have.insert((r.kind, r.id));
            }
            latest.insert((r.kind, r.id), r);
        }
        let found = |(s, m): (i16, i16)| {
            have.contains(&(rled, s))
                || have.contains(&(rle8, s))
                || (have.contains(&(pict, s)) && (m <= 0 || have.contains(&(pict, m))))
        };
        let refs = |d: &[u8]| (Ev(d).w(0, 0), Ev(d).w(2, 0));
        // The records of a type as the game ends up with them: the plug-in's, else the TC's.
        let records = |kind: OsType| {
            let mut m: BTreeMap<i16, &[u8]> = BTreeMap::new();
            for ((k, id), r) in &base.res {
                if *k == kind {
                    m.insert(*id, &r.data);
                }
            }
            for ((k, id), r) in &latest {
                if *k == kind {
                    m.insert(*id, &r.data);
                }
            }
            m
        };
        let uses = |kind: &str, at: usize, v: i16| {
            records(ty(kind)).values().any(|d| Ev(d).w(at, -1) == v)
        };
        let used = |kind: OsType, id: i16| {
            if kind == shan {
                return records(ty("shïp")).contains_key(&id);
            }
            match id {
                1000..=2047 => uses("spöb", 4, id - 1000),
                3000..=3255 => uses("wëap", 14, id - 3000),
                400..=463 => uses("bööm", 4, id - 400),
                // Nova's own: interface sprites and asteroids.
                500..=504 | 600..=610 | 650 | 700 | 800..=815 => true,
                _ => false,
            }
        };
        for (&(kind, id), r) in &latest {
            if (kind != spin && kind != shan) || r.data.len() < 4 {
                continue;
            }
            let (s, m) = refs(&r.data);
            if found((s, m)) {
                if !latest.contains_key(&(rled, s))
                    && let Some((data, what)) = fit_to_tc(kind, id, &r.data, base)
                {
                    fits.insert((kind, id), data);
                    fitted.push(what);
                }
                continue;
            }
            let what = format!("{kind} {id} ({s}/{m})");
            match base.get(kind, id) {
                Some(b) if refs(&b.data) == (s, m) => {}
                Some(_) => {
                    drop.insert((kind, id));
                    kept_tc.push(what);
                }
                None if !used(kind, id) => {
                    drop.insert((kind, id));
                    unused.push(what);
                }
                None => risky.push(what),
            }
        }
    }
    for f in out.iter_mut() {
        f.resources.retain(|r| !drop.contains(&(r.kind, r.id)));
        for r in &mut f.resources {
            if let Some(d) = fits.get(&(r.kind, r.id)) {
                r.data = d.clone();
            }
        }
    }
    let mut notes = Vec::new();
    if !fitted.is_empty() {
        notes.push(format!(
            "frames fitted to the TC's sheets they use, which have no more: {}",
            fitted.join(", ")
        ));
    }
    if !kept_tc.is_empty() {
        notes.push(format!(
            "the TC's own sprites kept where the plug-in's name sheets that are in neither it nor \
             the TC: {}",
            kept_tc.join(", ")
        ));
    }
    if !unused.is_empty() {
        notes.push(format!(
            "left out, as nothing uses them and their sheets are in neither the plug-in nor the \
             TC: {}",
            unused.join(", ")
        ));
    }
    if !risky.is_empty() {
        notes.push(format!(
            "sprites missing: {} name sheets in neither the plug-in nor the TC (the original \
             game's or another plug-in's); the game stops when it draws one",
            risky.join(", ")
        ));
    }
    notes
}

/// A `spïn` or `shän` of the plug-in's that uses one of the TC's `rlëD`s, with frames of another
/// size or more of them than the sheet has (the game reads past its last frame and crashes), made
/// to fit it: the TC's own record's frames where it has one for the same sheet, else the sheet's.
/// Returns the record and what changed, or `None` when it fits.
fn fit_to_tc(kind: OsType, id: i16, data: &[u8], base: &Base) -> Option<(Vec<u8>, String)> {
    let shan = kind == ty("shän");
    let s = Ev(data).w(0, 0);
    let sheet = &base.get(ty("rlëD"), s)?.data;
    let sheet = Ev(sheet);
    let (w, h, count) = (sheet.w(0, 0), sheet.w(2, 0), sheet.w(8, 1).max(1));
    // The frame size, and the count: sets × frames in each (shän), or tiles across × down.
    let (sx, sy, a, b) = if shan { (6, 8, 4, 52) } else { (4, 6, 8, 10) };
    let e = Ev(data);
    let frames = e.w(a, 1) as i32 * e.w(b, 1) as i32;
    if e.w(sx, 0) == w && e.w(sy, 0) == h && frames <= count as i32 {
        return None;
    }
    let mut n = Nv(data.to_vec());
    match base.get(kind, id).filter(|t| Ev(&t.data).w(0, 0) == s) {
        Some(t) => {
            for o in [sx, sy, a, b] {
                n.set(o, Ev(&t.data).w(o, 0));
            }
        }
        None => {
            n.set(sx, w);
            n.set(sy, h);
            let side = (1..=count).find(|k| k * k == count);
            let (ta, tb) = match side {
                _ if shan => (1, count),
                Some(k) => (k, k),
                None => (count, 1),
            };
            n.set(a, ta);
            n.set(b, tb);
        }
    }
    let what = format!(
        "{kind} {id} ({}×{} of {}×{} -> {}×{} of {}×{})",
        e.w(a, 1),
        e.w(b, 1),
        e.w(sx, 0),
        e.w(sy, 0),
        n.get(a),
        n.get(b),
        n.get(sx),
        n.get(sy)
    );
    Some((n.0, what))
}

// ---------------------------------------------------------------------------------------------
// Reading EV records and writing Nova ones

/// An EV or EV Override record: fields past its end read as the given default.
struct Ev<'a>(&'a [u8]);

impl Ev<'_> {
    fn has(&self, o: usize) -> bool {
        o + 2 <= self.0.len()
    }
    fn w(&self, o: usize, default: i16) -> i16 {
        if self.has(o) {
            i16::from_be_bytes([self.0[o], self.0[o + 1]])
        } else {
            default
        }
    }
    fn u(&self, o: usize) -> u16 {
        self.w(o, 0) as u16
    }
    fn l(&self, o: usize) -> i32 {
        if o + 4 <= self.0.len() {
            i32::from_be_bytes([self.0[o], self.0[o + 1], self.0[o + 2], self.0[o + 3]])
        } else {
            0
        }
    }
}

/// A Nova record being written.
struct Nv(Vec<u8>);

impl Nv {
    fn set(&mut self, o: usize, v: i16) {
        self.0[o..o + 2].copy_from_slice(&v.to_be_bytes());
    }
    fn setu(&mut self, o: usize, v: u16) {
        self.0[o..o + 2].copy_from_slice(&v.to_be_bytes());
    }
    fn setl(&mut self, o: usize, v: i32) {
        self.0[o..o + 4].copy_from_slice(&v.to_be_bytes());
    }
    fn get(&self, o: usize) -> i16 {
        i16::from_be_bytes([self.0[o], self.0[o + 1]])
    }
    /// Text in a fixed field, cut to fit with a zero after it.
    fn text(&mut self, o: usize, len: usize, s: &[u8]) {
        let n = s.len().min(len - 1);
        self.0[o..o + len].fill(0);
        self.0[o..o + n].copy_from_slice(&s[..n]);
    }
    fn get_text(&self, o: usize, len: usize) -> &[u8] {
        let f = &self.0[o..o + len];
        &f[..f.iter().position(|&b| b == 0).unwrap_or(len)]
    }
}

/// Rounded to the nearest, halves up: `v * num / den`.
fn scale(v: i16, num: i32, den: i32) -> i16 {
    let x = v as i32 * num;
    let r = (2 * x + den).div_euclid(2 * den);
    r.clamp(i16::MIN as i32, i16::MAX as i32) as i16
}

fn size_of(kind: &str) -> usize {
    DATA_TYPES
        .iter()
        .find(|(t, _)| *t == kind)
        .map(|(_, s)| *s)
        .unwrap_or(0)
}

/// A new record: zeros, with the values the TCs give every record of the type (IDs that point
/// nowhere are -1).
fn fresh(kind: &str) -> Nv {
    let mut n = Nv(vec![0; size_of(kind)]);
    let minus_one: &[usize] = match kind {
        "shïp" => &[
            78, 80, 82, 84, 880, 882, 884, 886, 1742, 1744, 1746, 1748, 1832, 1842,
        ],
        "wëap" => &[32, 64],
        "oütf" => &[18, 22, 26, 1010],
        "spöb" => &[
            24, 26, 28, 38, 40, 42, 44, 46, 48, 50, 52, 570, 572, 574, 576, 578, 580, 1092, 1094,
            1096, 1098, 1100,
        ],
        "sÿst" => &[
            4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 42, 44, 46,
            48, 50, 52, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76, 78, 80, 82, 104, 110, 112,
            114, 116, 118, 120, 122, 124, 406,
        ],
        "gövt" => &[24, 26, 28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 172, 174],
        "düde" => &[
            8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32, 34, 36, 38,
        ],
        "përs" => &[12, 14, 16, 18, 42, 48],
        "mïsn" => &[50, 62, 68, 88, 90],
        "flët" => &[0, 2, 4, 6, 8, 286],
        "jünk" => &[0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30],
        "shän" => &[12, 14, 22, 24, 30, 32, 38, 40, 64, 66],
        _ => &[],
    };
    for &o in minus_one {
        n.set(o, -1);
    }
    match kind {
        "shïp" => {
            n.set(56, 3);
            n.set(904, 100);
            n.set(906, 100);
            n.setu(1830, 0x0100);
        }
        "oütf" => n.set(1008, 100),
        "sÿst" => n.set(148, 3),
        "gövt" => {
            n.setu(4, 0x0004);
            n.set(22, 32767);
            n.set(48, 100);
        }
        "düde" => n.setu(6, 0x8000),
        "mïsn" => n.set(66, 1),
        "shän" => n.set(4, 1),
        _ => {}
    }
    n
}

/// Mission bits as an NCB test: each set bit (0-9999) must be set, each 1000-1999 bit clear.
fn ncb_test(bits: &[i16]) -> String {
    let terms: Vec<String> = bits.iter().filter_map(|&b| ncb_term(b)).collect();
    terms.join(" & ")
}

/// Mission bits as an NCB set expression: set 0-511, clear 1000-1511.
fn ncb_set(bits: &[i16]) -> String {
    let terms: Vec<String> = bits.iter().filter_map(|&b| ncb_term(b)).collect();
    terms.join(" ")
}

fn ncb_term(b: i16) -> Option<String> {
    match b {
        0..=999 => Some(format!("b{b}")),
        1000..=1999 => Some(format!("!b{}", b - 1000)),
        _ => None,
    }
}

// ---------------------------------------------------------------------------------------------
// Names

/// The names EV and EV Override keep in string lists (`STR#`, one entry per item from 128) and
/// patch with single strings (`STR `, from an ID per item), and where Nova keeps them in the
/// record: (type, list, first patch, offset, length). The comm dialog's ship names are list 5006
/// (the TCs' comm names agree with it); list 6002 holds the names for independent ships, which
/// Nova lacks, and only names new ships that have no other (see [`INDEPENDENT`]).
const NAMES: [(&str, i16, i16, usize, usize); 10] = [
    ("shïp", 5001, 3600, 1486, 64),
    ("shïp", 5006, 3800, 1550, 32),
    ("shïp", 5002, 3700, 1582, 128),
    ("oütf", 5000, 3000, 811, 64),
    ("oütf", 5004, 3200, 875, 64),
    ("oütf", 5005, 3400, 939, 65),
    ("gövt", 6001, 4200, 52, 16),
    ("gövt", 6000, 4000, 68, 16),
    ("jünk", 4006, 8200, 38, 64),
    ("jünk", 4005, 8000, 102, 64),
];

/// The comm dialog's names for independent ships: (list, first patch).
const INDEPENDENT: (i16, i16) = (6002, 3900);

/// Whether a string resource is one of [`NAMES`]' lists or patches, or [`INDEPENDENT`]'s, which
/// go into the records.
fn is_name_string(kind: &str, id: i16) -> bool {
    let ships = [5001, 5002, 5006, INDEPENDENT.0];
    NAMES
        .iter()
        .map(|&(_, list, patch, _, _)| (list, patch))
        .chain([INDEPENDENT])
        .any(|(list, patch)| {
            let count = if ships.contains(&list) { 64 } else { 128 };
            (kind == "STR#" && id == list)
                || (kind == "STR " && (patch..patch + count).contains(&id))
        })
}

/// A name from a list or patch, unless it is no name: one with control characters (a list read
/// past its end), or just its item's ID (a placeholder).
fn name_like(s: Vec<u8>, id: i16) -> Option<Vec<u8>> {
    let placeholder = s == id.to_string().as_bytes();
    (!placeholder && !s.iter().any(|&b| b < 0x20)).then_some(s)
}

/// The other strings EV and EV Override patch one at a time (`STR `, Bible appendix III), and the
/// list each goes into, which Nova and the TCs keep at the same ID: (first patch, count, list).
/// Patch `first + k` is the list's entry `k`.
const PATCHED: [(i16, i16, i16); 9] = [
    (1000, 1501, 1000), // message buoys
    (5000, 512, 7101),  // hail quotes
    (7000, 64, 1100),   // stellar types
    (9000, 64, 4000),   // cargo names
    (9100, 64, 4001),   // lowercase cargo names
    (9200, 64, 4002),   // cargo abbreviations
    (9300, 6, 4004),    // base prices
    (9400, 6, 4003),    // cargo abbreviations for the status display
    (12000, 512, 7100), // përs comm quotes
];

/// Disaster news (`STR ` 6000-6127, list 8102): Nova's disasters have no news of their own.
const DISASTER_NEWS: std::ops::Range<i16> = 6000..6128;

/// The list and entry a `STR ` patch goes into. The governments' greetings, ten each from 10000
/// (independent ships first), are lists 6999 (independent), 7000 (government 128) and on.
fn patched_entry(id: i16) -> Option<(i16, usize)> {
    if (10000..11290).contains(&id) {
        let k = (id - 10000) as usize;
        return Some((6999 + (k / 10) as i16, k % 10));
    }
    PATCHED
        .iter()
        .find(|&&(first, count, _)| (first..first + count).contains(&id))
        .map(|&(first, _, list)| (list, (id - first) as usize))
}

fn encode_str_list(list: &[Vec<u8>]) -> Vec<u8> {
    let mut d = (list.len() as u16).to_be_bytes().to_vec();
    for s in list {
        let s = &s[..s.len().min(255)];
        d.push(s.len() as u8);
        d.extend_from_slice(s);
    }
    d
}

/// A dude's `InfoTypes` (what hailing its ships tells you) as Nova's bits. EV and EV Override add
/// decimal values: 1000 good prices, 2000 disaster news, 4xxx the advice in `STR#` 7500 + xxx.
/// Nova has the same as hex bits (0x1000, 0x2000, 0x4000 + xxx), as the TCs' makers wrote the few
/// they set. `None` for 0 or below, the original games' -1, which leaves the TC's value (mostly
/// 0x8000, the government's own hails); digits past the thousands without 4000 are nothing.
fn info_types(v: i16) -> Option<u16> {
    if v <= 0 {
        return None;
    }
    let (t, d) = (v / 1000, v % 1000);
    let mut bits = 0;
    if t & 1 != 0 {
        bits |= 0x1000;
    }
    if t & 2 != 0 {
        bits |= 0x2000;
    }
    if t & 4 != 0 {
        bits |= 0x4000 | d as u16;
    }
    (bits != 0).then_some(bits)
}

// ---------------------------------------------------------------------------------------------
// IDs

/// EV and EV Override ship IDs that the TCs moved: the forklift ship (191) is Nova's 895.
fn ship_ref(v: i16) -> i16 {
    match v {
        191 => 895,
        1191 => 1895,
        _ => v,
    }
}

fn pers_ref(v: i16) -> i16 {
    if v == 638 { 1150 } else { v }
}

/// Where a resource goes: its type and ID in Nova's numbering, or `None` to leave it out.
fn target(kind: &str, id: i16) -> Option<(&'static str, i16)> {
    let k: &'static str = match kind {
        "shïp" => return Some(("shïp", ship_ref(id))),
        "përs" => return Some(("përs", pers_ref(id))),
        "dësc" => {
            return Some((
                "dësc",
                match id {
                    2000..=2063 => id - 2000 + 13000,
                    2100..=2163 => id - 2100 + 14000,
                    _ => id,
                },
            ));
        }
        "spïn" => {
            return match id {
                128..=191 => Some(("shän", ship_ref(id))),
                200..=263 => Some(("spïn", id - 200 + 3000)),
                300..=363 => Some(("spïn", id - 300 + 1000)),
                _ => Some(("spïn", id)),
            };
        }
        "PICT" => {
            return match id {
                // The shipyard's and outfitter's menu pictures; Nova has no use for them.
                5100..=5299 | 6100..=6299 => None,
                // Outfit pictures past the menu's, which EV Override moved up by 200.
                6300..=6327 => Some(("PICT", id - 200)),
                _ => Some(("PICT", id)),
            };
        }
        "STR#" => "STR#",
        "STR " => "STR ",
        "sÿst" => "sÿst",
        "spöb" => "spöb",
        "wëap" => "wëap",
        "oütf" => "oütf",
        "düde" => "düde",
        "gövt" => "gövt",
        "mïsn" => "mïsn",
        "öops" => "öops",
        "nëbu" => "nëbu",
        "flët" => "flët",
        "jünk" => "jünk",
        "snd " => "snd ",
        "cicn" => "cicn",
        "ppat" => "ppat",
        _ => return None,
    };
    Some((k, id))
}

// ---------------------------------------------------------------------------------------------

/// Sprites made from `PICT` sheets: (sheet ID, its `rlëD`), and the sheets and masks used up.
struct Sprites {
    made: Vec<(i16, Resource)>,
    used: BTreeSet<i16>,
    /// Frames a `spïn` declared wrongly, put right: its sheet, its frame size and counts as
    /// declared (bytes 4 to 11), and as the sheet has them.
    grids: Vec<(i16, Vec<u8>, [i16; 4])>,
}

struct Cx<'a> {
    game: Game,
    all: HashMap<(OsType, i16), &'a Resource>,
    base: &'a Base,
    dropped: BTreeMap<String, usize>,
    notes: Vec<String>,
    /// Scan mask bits given to governments the plug-in's missions scan for (see `plan_scans`).
    scan_bits: BTreeMap<i16, u16>,
    /// Name lists and patches written into the records.
    folded: usize,
    /// The string lists that `STR ` patches were written into (see `patch_lists`).
    patched: BTreeSet<i16>,
    /// Weapons whose flags meant something else in EV or EV Override, cleared: decoys (0x0020),
    /// and EV Override's own weapon offset (0x0080).
    decoys: Vec<i16>,
    unoffset: Vec<i16>,
}

impl<'a> Cx<'a> {
    fn new(game: Game, all: HashMap<(OsType, i16), &'a Resource>, base: &'a Base) -> Cx<'a> {
        Cx {
            game,
            all,
            base,
            dropped: BTreeMap::new(),
            notes: Vec::new(),
            scan_bits: BTreeMap::new(),
            folded: 0,
            patched: BTreeSet::new(),
            decoys: Vec::new(),
            unoffset: Vec::new(),
        }
    }

    /// The TC's records that the plug-in renames through `STR ` patches alone, without a record of
    /// its own: each with the new names, and the index of the file the patches came in.
    fn renamed(&self, files: &[ResourceFile]) -> Vec<(usize, Resource)> {
        let mut out: BTreeMap<(&str, i16), (usize, Nv)> = BTreeMap::new();
        for &(kind, _, patch, at, len) in &NAMES {
            // EV Override has 64 ships and 128 of the rest; its ship patches are 100 apart.
            let count = if kind == "shïp" { 64 } else { 128 };
            for i in 0..count {
                let ev_id = 128 + i;
                let (nk, id) = target(kind, ev_id).unwrap_or((kind, ev_id));
                if self.mine(kind, ev_id).is_some() {
                    continue; // ported with its record
                }
                // Only a patch: a list the plug-in carries is mostly the original game's, which
                // the TC changed in places on purpose.
                let Some(name) = self.patch_string(patch, ev_id) else {
                    continue;
                };
                let Some(tc) = self.base.get(ty(nk), id) else {
                    continue;
                };
                let entry = out
                    .entry((nk, id))
                    .or_insert_with(|| (0, Nv(tc.data.clone())));
                if entry.1.get_text(at, len) == name.as_slice() {
                    continue;
                }
                entry.1.text(at, len, &name);
                let from = files
                    .iter()
                    .rposition(|f| f.get(ty("STR "), patch + i).is_some())
                    .unwrap_or(0);
                entry.0 = entry.0.max(from);
            }
        }
        out.into_iter()
            .filter_map(|((nk, id), (file, n))| {
                let tc = self.base.get(ty(nk), id)?;
                (n.0 != tc.data).then(|| {
                    (
                        file,
                        Resource {
                            data: n.0,
                            ..tc.clone()
                        },
                    )
                })
            })
            .collect()
    }

    /// The string lists the plug-in's `STR ` patches change, as Nova has no patches: each the
    /// plug-in's own list, else the TC's, with the patches written in, and the index of the file
    /// the last of them came in.
    fn patch_lists(&mut self, files: &[ResourceFile]) -> Vec<(usize, Resource)> {
        let mut lists: BTreeMap<i16, (usize, Vec<(usize, i16)>)> = BTreeMap::new();
        for (f, rf) in files.iter().enumerate() {
            for r in rf.resources.iter().filter(|r| r.kind == ty("STR ")) {
                if let Some((list, k)) = patched_entry(r.id) {
                    let e = lists.entry(list).or_default();
                    e.0 = f;
                    e.1.push((k, r.id));
                }
            }
        }
        let mut out = Vec::new();
        for (list, (file, entries)) in lists {
            let from = self
                .mine("STR#", list)
                .or_else(|| self.base.get(ty("STR#"), list));
            let mut strings = from.map(|r| str_list(&r.data)).unwrap_or_default();
            for (k, id) in entries {
                // The later file's patch, as the game loads them.
                let Some(r) = self.mine("STR ", id) else {
                    continue;
                };
                let n = r.data.first().copied().unwrap_or(0) as usize;
                let text = r.data.get(1..1 + n).unwrap_or_default().to_vec();
                if strings.len() <= k {
                    strings.resize(k + 1, Vec::new());
                }
                strings[k] = text;
            }
            self.patched.insert(list);
            out.push((
                file,
                Resource {
                    kind: ty("STR#"),
                    id: list,
                    name: from.map(|r| r.name.clone()).unwrap_or_default(),
                    attributes: from.map(|r| r.attributes).unwrap_or(0),
                    data: encode_str_list(&strings),
                },
            ));
        }
        out
    }

    fn mine(&self, kind: &str, id: i16) -> Option<&'a Resource> {
        self.all.get(&(ty(kind), id)).copied()
    }

    /// The record to start from: the TC's, made Nova's size, or a new one.
    fn start(&self, kind: &str, id: i16) -> Nv {
        match self.base.get(ty(kind), id) {
            Some(r) => {
                let mut d = r.data.clone();
                d.resize(size_of(kind).max(d.len()), 0);
                Nv(d)
            }
            None => fresh(kind),
        }
    }

    fn is_base(&self, kind: &str, id: i16) -> bool {
        self.base.get(ty(kind), id).is_some()
    }

    /// A string the plug-in gives for an item: its `STR ` patch (`patch` + the item's index), else
    /// its entry in the plug-in's `STR#` list.
    fn string(&self, list: i16, patch: i16, id: i16) -> Option<Vec<u8>> {
        if let Some(s) = self.patch_string(patch, id) {
            return Some(s);
        }
        let i = usize::try_from(id as i32 - 128).ok()?;
        let r = self.mine("STR#", list)?;
        // A blank entry is one the list leaves unset (a blank patch is meant).
        let s = str_list(&r.data)
            .into_iter()
            .nth(i)
            .filter(|s| !s.is_empty())?;
        // EV's list 6001 lacks an entry, so that from 143 on each names the next government; the
        // TC set it right. An entry that is the TC's for the next one is the original's.
        if self.game == Game::Classic && list == 6001 && id >= 143 {
            let next = self.base.get(ty("gövt"), id + 1);
            if next.is_some_and(|g| Nv(g.data.clone()).get_text(52, 16) == s.as_slice()) {
                return None;
            }
        }
        name_like(s, id)
    }

    /// The plug-in's `STR ` patch for an item (`patch` + the item's index).
    fn patch_string(&self, patch: i16, id: i16) -> Option<Vec<u8>> {
        let i = id as i32 - 128;
        if !(0..1000).contains(&i) {
            return None;
        }
        let r = self.mine("STR ", (patch as i32 + i) as i16)?;
        let n = *r.data.first()? as usize;
        name_like(r.data.get(1..1 + n)?.to_vec(), id)
    }

    fn port_one(&mut self, r: &Resource, sprites: &Sprites) -> Vec<Resource> {
        let kind = r.kind.text();
        if kind == "PICT" && sprites.used.contains(&r.id) {
            return Vec::new();
        }
        if is_name_string(&kind, r.id) {
            self.folded += 1;
            return Vec::new();
        }
        if kind == "STR " && DISASTER_NEWS.contains(&r.id) {
            *self
                .dropped
                .entry("STR  (disaster news)".into())
                .or_default() += 1;
            return Vec::new();
        }
        // Patches and the lists they change come out merged (see `patch_lists`).
        if (kind == "STR " && patched_entry(r.id).is_some())
            || (kind == "STR#" && self.patched.contains(&r.id))
        {
            return Vec::new();
        }
        if kind == "yëä®" && self.game == Game::Override && r.id == 128 {
            return self.year(r).into_iter().collect();
        }
        if kind == "dëqt" && self.game == Game::Override && !r.name.is_empty() {
            return self.movie_alone(r).into_iter().collect();
        }
        let Some((nk, nid)) = target(&kind, r.id) else {
            *self.dropped.entry(kind).or_default() += 1;
            return Vec::new();
        };
        // A sprite's frames, put right where the sheet showed them declared wrongly.
        let fixed = (kind == "spïn")
            .then(|| {
                let sheet = Ev(&r.data).w(0, -1);
                let (_, _, grid) = sprites
                    .grids
                    .iter()
                    .find(|(s, declared, _)| *s == sheet && r.data.get(4..12) == Some(declared))?;
                let mut d = r.data.clone();
                for (k, v) in grid.iter().enumerate() {
                    d[4 + 2 * k..6 + 2 * k].copy_from_slice(&v.to_be_bytes());
                }
                Some(d)
            })
            .flatten();
        let input = fixed.as_deref().unwrap_or(&r.data);
        let e = Ev(input);
        let data = match nk {
            "shïp" => self.ship(nid, &e, &r.name),
            "wëap" => self.weapon(&e, nid),
            "oütf" => self.outfit(nid, &e, &r.name),
            "spöb" => self.stellar(nid, &e),
            "sÿst" => self.system(nid, &e),
            "gövt" => self.govt(nid, &e, &r.name),
            "düde" => self.dude(nid, &e),
            "përs" => self.pers(nid, &e),
            "mïsn" => self.mission(nid, &e),
            "flët" => self.fleet(nid, &e),
            "öops" => self.disaster(nid, &e),
            "jünk" => self.junk(nid, &e, &r.name),
            "nëbu" => self.nebula(nid, &e),
            "shän" => self.shan(nid, &e),
            "dësc" => self.with_movie(r.id, desc(&r.data)),
            _ => input.to_vec(),
        };
        vec![Resource {
            kind: ty(nk),
            id: nid,
            name: r.name.clone(),
            attributes: r.attributes,
            data,
        }]
    }

    /// EV Override's `yëä®` 128: what it adds to 1998, the year a new pilot starts in (its own
    /// 150 makes the TC's 2148). Nova has the year in `chär`, so another offset comes out as the
    /// TC's `chär` 128 with that year. EV never read `yëä®`, so its plug-ins' are left out.
    fn year(&mut self, r: &Resource) -> Option<Resource> {
        let offset = Ev(&r.data).w(0, 150);
        if offset == 150 {
            return None;
        }
        let Some(tc) = self.base.get(ty("chär"), 128) else {
            *self.dropped.entry("yëä®".into()).or_default() += 1;
            return None;
        };
        let year = (1998 + offset as i32).clamp(1, i16::MAX as i32) as i16;
        let mut n = Nv(tc.data.clone());
        n.set(312, year);
        self.notes.push(format!(
            "yëä® 128: a new pilot starts in {year} (the TC's chär 128 with that year)"
        ));
        Some(Resource {
            data: n.0,
            ..tc.clone()
        })
    }

    /// A `dësc` with the movie EV Override's `dëqt` of the same ID plays with it: the file the
    /// `dëqt`'s name gives, before the text (flags 0), after it (1) or instead of it (2). Nova's
    /// `dësc` names the movie itself (MovieFile, found in `Nova Files` or the plug-ins), with 0x0001
    /// for after; it has no "instead", so that one plays before the text. A `dëqt` with no name
    /// plays nothing, and EV has none.
    fn with_movie(&mut self, id: i16, d: Vec<u8>) -> Vec<u8> {
        if self.game != Game::Override {
            return d;
        }
        let Some(q) = self.mine("dëqt", id).filter(|q| !q.name.is_empty()) else {
            return d;
        };
        // The file as the converter names it: with `.mov` if it lacks it.
        let mut file = q.name.clone();
        if !file.to_ascii_lowercase().ends_with(b".mov") {
            file.extend_from_slice(b".mov");
        }
        let flags = Ev(&q.data).w(0, 0);
        let when = match flags {
            1 => "after the text",
            2 => "before the text (EV Override played it instead of the text; Nova can't)",
            _ => "before the text",
        };
        self.notes.push(format!(
            "dëqt {id}: {} plays {when}",
            macroman::decode(&file)
        ));
        movie_in_desc(d, &file, if flags == 1 { 0x0001 } else { 0 })
    }

    /// A `dëqt` for a description the plug-in doesn't have: the TC's, or one with no text, with the
    /// movie. `None` where the plug-in's own `dësc` takes it (`with_movie`).
    fn movie_alone(&mut self, r: &Resource) -> Option<Resource> {
        if self.mine("dësc", r.id).is_some() {
            return None;
        }
        let (_, nid) = target("dësc", r.id)?;
        let (data, name, attributes) = match self.base.get(ty("dësc"), nid) {
            Some(tc) => (tc.data.clone(), tc.name.clone(), tc.attributes),
            None => {
                self.notes.push(format!(
                    "dëqt {}: neither the plug-in nor the TC has dësc {nid}, so the movie comes \
                     with one that has no text",
                    r.id
                ));
                (desc(&[]), Vec::new(), 0)
            }
        };
        Some(Resource {
            kind: ty("dësc"),
            id: nid,
            name,
            attributes,
            data: self.with_movie(r.id, data),
        })
    }

    // -----------------------------------------------------------------------------------------
    // Records

    fn ship(&mut self, id: i16, e: &Ev, name: &[u8]) -> Vec<u8> {
        let mut n = self.start("shïp", id);
        for o in [0, 2, 10, 12, 42, 44, 46, 62, 64, 66, 68, 72] {
            n.set(o, e.w(o, 0));
        }
        n.set(4, scale(e.w(4, 0), 9, 4));
        n.set(6, scale(e.w(6, 0), 3, 2));
        n.set(8, e.w(8, 0).saturating_mul(15));
        n.set(14, e.w(14, 0).max(1));
        let (shield, re) = (e.w(2, 0), e.w(16, 0));
        n.set(
            16,
            if re > 0 {
                scale(shield, 15, re as i32)
            } else {
                0
            },
        );
        for k in 0..4 {
            let w = e.w(18 + 2 * k, -1);
            n.set(18 + 2 * k, if w > 0 { w } else { 0 });
            n.set(26 + 2 * k, e.w(26 + 2 * k, 0));
            n.set(34 + 2 * k, e.w(34 + 2 * k, 0));
        }
        n.setl(48, e.l(48));
        n.set(52, scale(e.w(52, 0), 2, 3));
        let mass = e.w(62, 0);
        let big = if self.game == Game::Classic { 100 } else { 60 };
        n.set(58, if mass >= big { 1004 } else { 4 });
        n.set(70, e.w(68, 0).saturating_mul(10));
        // 0x0080 (fire unguided shots from ShotXOffset) becomes the gun exit points in `shän`.
        n.setu(74, e.u(74) & !0x0080);
        if e.has(78) {
            for k in 0..4 {
                n.set(78 + 2 * k, e.w(78 + 2 * k, -1));
                n.set(86 + 2 * k, e.w(86 + 2 * k, 0));
            }
            n.set(94, scale(e.w(94, 0), 2, 3));
            n.set(96, e.w(96, 0));
        }
        let avail = ncb_test(&[e.w(70, -1)]);
        n.text(108, 255, avail.as_bytes());
        // Tech 9999 and up is never sold (EV's 9999, EV Override's 32767): the TCs mostly make
        // such ships neither bought nor hired.
        let hidden = e.w(46, 0) >= 9999;
        if hidden {
            n.set(904, 0);
        }
        n.set(906, if avail.is_empty() && !hidden { 100 } else { 0 });
        let ev_id = if id == 895 { 191 } else { id };
        if let Some(s) = self.string(5001, 3600, ev_id) {
            n.text(1486, 64, &s);
        }
        let comm = self.string(5006, 3800, ev_id).or_else(|| {
            // A new ship with no comm name but one for when it flies independent.
            let (list, patch) = INDEPENDENT;
            (!self.is_base("shïp", id))
                .then(|| self.string(list, patch, ev_id))
                .flatten()
        });
        if let Some(s) = comm {
            n.text(1550, 32, &s);
        }
        if let Some(s) = self.string(5002, 3700, ev_id) {
            n.text(1582, 128, &s);
        }
        if !self.is_base("shïp", id) {
            if n.get_text(1486, 64).is_empty() {
                n.text(1486, 64, name);
            }
            if n.get_text(1550, 32).is_empty() {
                let short = n.get_text(1486, 64).to_vec();
                n.text(1550, 32, &short);
            }
        }
        n.0
    }

    fn weapon(&mut self, e: &Ev, id: i16) -> Vec<u8> {
        let mut n = self.start("wëap", id);
        let guidance = e.w(8, -1);
        let beam = matches!(guidance, 0 | 3);
        let scaled = |v: i16, num, den| if beam { v } else { scale(v, num, den) };
        n.set(0, scaled(e.w(0, 0), 2, 3));
        n.set(2, scaled(e.w(2, 0), 2, 3));
        n.set(4, e.w(4, 0));
        n.set(6, e.w(6, 0));
        n.set(8, if guidance == 2 { 1 } else { guidance });
        let ammo = e.w(12, -1);
        n.set(
            12,
            match ammo {
                _ if guidance == 99 => ship_ref(ammo),
                i16::MIN..=-1000 => (-1000i32 - (-(ammo as i32) - 1000) * 10).max(-32768) as i16,
                _ => ammo,
            },
        );
        for o in [16, 18, 26] {
            n.set(o, e.w(o, 0));
        }
        let explosion = e.w(22, -1);
        n.set(22, if explosion == 2 { 1002 } else { explosion });
        // 0x0020 is a decoy for missiles in EV and EV Override, which Nova has no flag for; its
        // 0x0020 passes through shields. EV Override's 0x0080 ignores the ship's weapon offset,
        // which Nova doesn't have; its 0x0080 can't be targeted by point defense.
        let mut flags = e.u(28);
        if flags & 0x0020 != 0 {
            flags &= !0x0020;
            self.decoys.push(id);
        }
        if self.game == Game::Override && flags & 0x0080 != 0 {
            flags &= !0x0080;
            self.unoffset.push(id);
        }
        n.setu(28, flags);
        if beam {
            n.set(10, 0);
            n.set(14, -1);
            n.set(24, 0);
            let impact = e.w(20, 0);
            n.set(
                20,
                if impact < 0 {
                    impact.saturating_mul(10)
                } else {
                    impact
                },
            );
            n.set(48, e.w(10, 0) / 50);
            n.set(50, e.w(24, 0) / 2);
            let (colour, corona) = beam_colours(e.w(14, -2));
            n.setl(54, colour as i32);
            n.setl(58, corona as i32);
        } else {
            n.set(10, scale(e.w(10, 0), 3, 2));
            n.set(14, e.w(14, 0));
            n.set(20, e.w(20, 0));
            n.set(24, e.w(24, 0));
        }
        let seeker = e.u(30);
        let guided = guidance == 1 || guidance == 2;
        n.setu(
            30,
            if guided && e.has(30) {
                (seeker & 0xC00B) | if seeker & 0x0FF0 != 0 { 0x0010 } else { 0 }
            } else if e.has(30) {
                0
            } else {
                n.get(30) as u16
            },
        );
        if e.has(30) {
            for k in 0..4 {
                let v = if guided && seeker & (0x0100 << k) != 0 {
                    100
                } else if guided && seeker & (0x0010 << k) != 0 {
                    50
                } else {
                    0
                };
                n.set(94 + 2 * k, v);
            }
        }
        if e.has(32) {
            n.set(32, e.w(32, -1));
            n.set(34, e.w(34, 0).max(0));
        }
        n.set(
            88,
            match guidance {
                -1 => 0,
                0 => 3,
                1 | 2 => 2,
                4 | 7 | 8 => 1,
                _ => -1,
            },
        );
        n.0
    }

    fn outfit(&mut self, id: i16, e: &Ev, name: &[u8]) -> Vec<u8> {
        let mut n = self.start("oütf", id);
        for o in [2, 4, 10] {
            n.set(o, e.w(o, 0));
        }
        n.setl(14, e.l(14));
        // EV Override for Nova marks turrets as guns too; EV Classic for Nova doesn't.
        let mut flags = e.u(12) | 0x4000;
        if flags & 0x0002 != 0 && self.game == Game::Override {
            flags |= 0x0001;
        }
        n.setu(12, flags);
        let mut avail = vec![e.w(0, -1)];
        let mut on_buy = Vec::new();
        let mut mods = Vec::new();
        for (t, v) in [(e.w(6, -1), e.w(8, 0)), (e.w(18, -1), e.w(20, 0))] {
            if t > 0 {
                mods.extend(outfit_mod(t, v, &mut on_buy));
            }
        }
        avail.retain(|&b| b >= 0);
        let (first, rest) = match mods.split_first() {
            Some((f, r)) => (*f, r.to_vec()),
            None => ((-1, 0), Vec::new()),
        };
        n.set(6, first.0);
        n.set(8, first.1);
        for k in 0..3 {
            let (t, v) = rest.get(k).copied().unwrap_or((-1, 0));
            n.set(18 + 4 * k, t);
            n.set(20 + 4 * k, v);
        }
        if rest.len() > 3 {
            self.notes.push(format!(
                "oütf {id}: more jamming than Nova's three extra functions hold; some left out"
            ));
        }
        n.text(46, 255, ncb_test(&avail).as_bytes());
        n.text(301, 255, ncb_set(&on_buy).as_bytes());
        // Tech 9999 and up is never sold: the TCs give it no chance of being offered, and EV
        // Override for Nova makes 32767 32766.
        let tech = e.w(4, 0);
        let hidden = tech >= 9999;
        if tech == 32767 {
            n.set(4, 32766);
        }
        n.set(1008, if hidden { 0 } else { 100 });
        n.set(1010, -1);
        let base = self.is_base("oütf", id);
        let lower = macroman::encode_lossy(&macroman::decode(name).to_lowercase());
        match self.string(5000, 3000, id) {
            Some(s) => n.text(811, 64, &s),
            None if !base => n.text(811, 64, name),
            None => {}
        }
        match self.string(5004, 3200, id) {
            Some(s) => n.text(875, 64, &s),
            None if !base => n.text(875, 64, &lower),
            None => {}
        }
        match self.string(5005, 3400, id) {
            Some(s) => n.text(939, 65, &s),
            None if !base => {
                let mut p = lower.clone();
                p.push(b's');
                n.text(939, 65, &p)
            }
            None => {}
        }
        n.0
    }

    fn stellar(&mut self, id: i16, e: &Ev) -> Vec<u8> {
        let mut n = self.start("spöb", id);
        for o in [0, 2, 4, 6, 8, 12, 20, 22, 24, 26, 28, 30] {
            n.set(o, e.w(o, 0));
        }
        let tech = e.w(12, 0);
        n.set(10, ((tech.max(1)) as i32 * 1000).min(32767) as i16);
        for o in [14, 16, 18] {
            let t = e.w(o, 0);
            n.set(o, if t == 0 { -1 } else { t });
        }
        n.0
    }

    fn system(&mut self, id: i16, e: &Ev) -> Vec<u8> {
        let mut n = self.start("sÿst", id);
        n.set(0, e.w(0, 0));
        n.set(2, e.w(2, 0));
        for k in 0..5 {
            n.set(4 + 2 * k, e.w(4 + 2 * k, -1));
        }
        for k in 0..11 {
            n.set(14 + 2 * k, e.w(50 + 2 * k, -1));
        }
        for k in 0..4 {
            n.set(36 + 2 * k, e.w(14 + 2 * k, -1));
            n.set(68 + 2 * k, e.w(22 + 2 * k, -1));
            n.set(84 + 2 * k, e.w(30 + 2 * k, 0));
            // EV's systems have no persons (EV Override's AlwaysPers).
            if e.has(72 + 2 * k) {
                n.set(110 + 2 * k, pers_ref(e.w(72 + 2 * k, 0)));
            }
        }
        for (o, f) in [(38, 100), (40, 102), (42, 104), (44, 106), (46, 108)] {
            n.set(f, e.w(o, 0));
        }
        n.text(150, 256, ncb_test(&[e.w(48, -1)]).as_bytes());
        n.0
    }

    fn govt(&mut self, id: i16, e: &Ev, name: &[u8]) -> Vec<u8> {
        let mut n = self.start("gövt", id);
        let jam = if self.game == Game::Classic {
            0
        } else {
            e.u(0)
        };
        n.setu(2, e.u(2) | if jam & 0x0100 != 0 { 0x0080 } else { 0 });
        for o in [8, 10, 12, 14, 16, 18, 20] {
            n.set(o, e.w(o, 0));
        }
        n.set(24, id);
        n.set(32, e.w(4, -1));
        n.set(40, e.w(6, -1));
        let base = self.is_base("gövt", id);
        match self.string(6001, 4200, id) {
            Some(s) => n.text(52, 16, &s),
            None if !base => n.text(52, 16, name),
            None => {}
        }
        match self.string(6000, 4000, id) {
            Some(s) => n.text(68, 16, &s),
            None if !base => n.text(68, 16, name),
            None => {}
        }
        if !base {
            n.text(100, 64, name);
        }
        if let Some(bit) = self.scan_bits.get(&id) {
            n.setu(50, n.get(50) as u16 | bit);
        }
        n.0
    }

    fn dude(&mut self, id: i16, e: &Ev) -> Vec<u8> {
        let mut n = self.start("düde", id);
        n.set(0, e.w(0, 0));
        n.set(2, e.w(18, -1));
        n.setu(4, e.u(20));
        for k in 0..4 {
            n.set(8 + 2 * k, ship_ref(e.w(2 + 2 * k, -1)));
            n.set(40 + 2 * k, e.w(10 + 2 * k, 0));
        }
        if let Some(info) = info_types(e.w(22, -1)) {
            n.setu(6, info);
        }
        if e.has(24) && (0..4).any(|k| e.w(24 + 2 * k, -1) >= 0) {
            self.notes.push(format!(
                "düde {id}: its ships' mission bits are left out, as Nova's dudes have none"
            ));
        }
        n.0
    }

    fn pers(&mut self, id: i16, e: &Ev) -> Vec<u8> {
        let mut n = self.start("përs", id);
        for o in (0..42).step_by(2) {
            n.set(o, e.w(o, 0));
        }
        n.set(10, ship_ref(e.w(10, 0)));
        for o in [44, 46, 48] {
            n.set(o, e.w(o, -1));
        }
        n.setu(50, e.u(50));
        n.text(52, 256, ncb_test(&[e.w(42, -1)]).as_bytes());
        n.0
    }

    fn mission(&mut self, id: i16, e: &Ev) -> Vec<u8> {
        let mut n = self.start("mïsn", id);
        for o in [
            0, 4, 6, 8, 10, 12, 14, 16, 20, 22, 32, 34, 36, 38, 42, 48, 52, 54, 56, 58, 60, 62, 64,
            66, 72, 74, 76,
        ] {
            n.set(o, e.w(o, -1));
        }
        // -1 is no cargo; -2 and below about that much, which the TCs make a third more.
        let qty = e.w(18, 0);
        n.set(
            18,
            if qty <= -2 {
                (qty as i32 * 4).div_euclid(3) as i16
            } else {
                qty
            },
        );
        let scan = e.w(24, -1);
        n.setu(24, self.scan_mask(id, scan));
        // EV and EV Override pay in items too, which Nova's pay codes mean otherwise: -20128..-20255
        // gives the item on success, -30128..-30255 at the start. Nova gives them by NCB.
        let pay = e.l(28);
        let (pay, item_at_start, item_at_end) = match pay {
            -20255..=-20128 => (0, None, Some(-pay - 20000)),
            -30255..=-30128 => (0, Some(-pay - 30000), None),
            p => (p, None, None),
        };
        n.setl(28, pay);
        let behaviour = e.w(40, -1);
        n.set(
            40,
            match behaviour {
                9 => -1,
                10 => 0,
                11 => 1,
                b => b,
            },
        );
        n.set(44, if matches!(behaviour, 9..=11) { 1 } else { 0 });
        let govt = e.w(46, -1);
        n.set(
            46,
            if self.game == Game::Override && (0..128).contains(&govt) {
                govt + 128
            } else {
                govt
            },
        );
        // 0x0020 takes a pre-paid item back on failure or abort (Nova's 0x0020 is "fails if
        // scanned", from FailIfScan) and 0x1000 is "critical", which Nova lacks.
        let ev_flags = e.u(80);
        let take_back = ev_flags & 0x0020 != 0;
        let flags = ev_flags & !0x1020 | if e.w(26, 0) != 0 { 0x0020 } else { 0 };
        n.setu(80, flags);
        // CanAbort: any nonzero value lets the player abort; Nova wants 1.
        n.set(66, (e.w(66, 0) != 0) as i16);
        // EV's missions end at the flags; the fields after are EV Override's.
        if e.has(88) {
            n.set(88, e.w(88, -1));
        }
        if e.has(90) {
            let ship = e.w(90, -1);
            n.set(90, if ship == 0 { -1 } else { ship_ref(ship) });
        }
        let comp = [e.w(44, -1), e.w(78, -1), e.w(82, -1), e.w(84, -1)];
        let clear = e.w(70, -1);
        let clear = if clear >= 0 { clear + 1000 } else { -1 };
        let give = |bits: String, item: Option<i32>, op: char| -> String {
            let item = item.map(|i| format!("{op}{i}"));
            [Some(bits), item]
                .into_iter()
                .flatten()
                .filter(|s| !s.is_empty())
                .collect::<Vec<_>>()
                .join(" ")
        };
        let returned = if take_back { item_at_start } else { None };
        let on_abort = if flags & 0x0001 != 0 {
            ncb_set(&comp)
        } else {
            String::new()
        };
        n.text(92, 255, ncb_test(&[e.w(2, -1), clear]).as_bytes());
        n.text(
            347,
            255,
            give(ncb_set(&[e.w(94, -1)]), item_at_start, 'g').as_bytes(),
        );
        n.text(602, 255, ncb_set(&[e.w(92, -1)]).as_bytes());
        n.text(857, 255, give(ncb_set(&comp), item_at_end, 'g').as_bytes());
        n.text(
            1112,
            255,
            give(ncb_set(&[e.w(50, -1), e.w(86, -1)]), returned, 'd').as_bytes(),
        );
        n.text(1367, 255, give(on_abort, returned, 'd').as_bytes());
        n.0
    }

    /// The scan mask a mission's scanning government has, in the TC (or this plug-in's version of
    /// it, which keeps the TC's mask).
    fn scan_mask(&mut self, mission: i16, govt: i16) -> u16 {
        if govt < 128 {
            return 0;
        }
        let mask = self.tc_scan_mask(govt) | self.scan_bits.get(&govt).copied().unwrap_or(0);
        if mask == 0 {
            self.notes.push(format!(
                "mïsn {mission}: scanned for by gövt {govt}, which neither the plug-in nor the TC \
                 has; left unscanned"
            ));
        }
        mask
    }

    fn tc_scan_mask(&self, govt: i16) -> u16 {
        self.base
            .get(ty("gövt"), govt)
            .map(|r| Ev(&r.data).u(50))
            .unwrap_or(0)
    }

    /// The TCs give scan masks only to the governments their own missions scan for. Each other
    /// government a plug-in's missions scan for gets one of the bits the TC leaves free: always
    /// the same bit for the same government, so plug-ins installed together agree (two
    /// governments sharing a bit only means each finds the other's contraband).
    fn plan_scans(&mut self) {
        let used = self
            .base
            .res
            .values()
            .filter(|r| r.kind == ty("gövt"))
            .fold(0u16, |m, r| m | Ev(&r.data).u(50));
        let free: Vec<u16> = (0..16)
            .map(|b| 1u16 << b)
            .filter(|b| used & b == 0)
            .collect();
        if free.is_empty() {
            return;
        }
        let mut scanned: Vec<i16> = self
            .all
            .iter()
            .filter(|((k, _), _)| *k == ty("mïsn"))
            .map(|(_, r)| Ev(&r.data).w(24, -1))
            .filter(|&g| g >= 128)
            .collect();
        scanned.sort_unstable();
        scanned.dedup();
        for g in scanned {
            let there = self.mine("gövt", g).is_some() || self.is_base("gövt", g);
            if there && self.tc_scan_mask(g) == 0 {
                let bit = free[(g as usize - 128) % free.len()];
                self.scan_bits.insert(g, bit);
            }
        }
    }

    fn fleet(&mut self, id: i16, e: &Ev) -> Vec<u8> {
        let mut n = self.start("flët", id);
        for o in (0..30).step_by(2) {
            n.set(o, e.w(o, 0));
        }
        for o in (0..10).step_by(2) {
            n.set(o, ship_ref(e.w(o, -1)));
        }
        n.text(30, 256, ncb_test(&[e.w(30, -1)]).as_bytes());
        n.0
    }

    fn disaster(&mut self, id: i16, e: &Ev) -> Vec<u8> {
        let mut n = self.start("öops", id);
        for o in (0..10).step_by(2) {
            n.set(o, e.w(o, 0));
        }
        // EV Override: 0-511 strikes when the bit is set, 1000-1511 only while it is set, 2000-2511
        // only while it is clear, 3000-3511 when it is cleared. Nova's disasters strike at random
        // while their test holds, the nearest it has to each.
        let bit = e.w(10, -1);
        let test = match bit {
            0..=511 => format!("b{bit}"),
            1000..=1511 => format!("b{}", bit - 1000),
            2000..=2511 => format!("!b{}", bit - 2000),
            3000..=3511 => format!("!b{}", bit - 3000),
            _ => String::new(),
        };
        n.text(10, 256, test.as_bytes());
        n.0
    }

    fn junk(&mut self, id: i16, e: &Ev, name: &[u8]) -> Vec<u8> {
        let mut n = self.start("jünk", id);
        n.set(0, e.w(0, -1));
        n.set(16, e.w(2, -1));
        n.set(32, e.w(4, 0));
        n.setu(34, e.u(6));
        let base = self.is_base("jünk", id);
        match self.string(4006, 8200, id) {
            Some(s) => n.text(38, 64, &s),
            None if !base => n.text(
                38,
                64,
                &macroman::encode_lossy(&macroman::decode(name).to_lowercase()),
            ),
            None => {}
        }
        match self.string(4005, 8000, id) {
            Some(s) => n.text(102, 64, &s),
            None if !base => n.text(102, 64, name),
            None => {}
        }
        n.0
    }

    fn nebula(&mut self, id: i16, e: &Ev) -> Vec<u8> {
        let mut n = self.start("nëbu", id);
        for o in (0..8).step_by(2) {
            n.set(o, e.w(o, 0));
        }
        n.0
    }

    /// A ship's sprite (`spïn` 128-191) as Nova's `shän`: one set of frames, no glow, lights or
    /// shield. The exit points are the TCs': guns, guided weapons and beams from the nose (half
    /// the frame forward), or guns side to side by the ship's `ShotXOffset` when its flag 0x0080
    /// asks for that; turrets at the ship's `TurretYDisp`.
    fn shan(&mut self, id: i16, e: &Ev) -> Vec<u8> {
        let mut n = self.start("shän", id);
        n.set(0, e.w(0, -1));
        n.set(2, e.w(2, -1));
        n.set(4, 1);
        n.set(6, e.w(4, 0));
        n.set(8, e.w(6, 0));
        n.set(52, e.w(8, 1).saturating_mul(e.w(10, 1)));
        let nose = e.w(6, 0) / 2;
        let ev_id = if id == 895 { 191 } else { id };
        let ship = self.mine("shïp", ev_id).map(|r| r.data.clone());
        // With no ship record of the plug-in's own, the TC's guns stay where they were.
        let side = match ship.as_deref().map(Ev) {
            Some(s) => (s.u(74) & 0x0080 != 0).then(|| s.w(76, 0)),
            None => Some(n.get(72)).filter(|&x| x != 0 && self.is_base("shän", id)),
        };
        for k in 0..4 {
            match side {
                Some(x) => {
                    n.set(72 + 2 * k, if k % 2 == 0 { x } else { -x });
                    n.set(80 + 2 * k, 0);
                }
                None => {
                    n.set(72 + 2 * k, 0);
                    n.set(80 + 2 * k, nose);
                }
            }
            if let Some(s) = ship.as_deref().map(Ev) {
                n.set(88 + 2 * k, 0);
                n.set(96 + 2 * k, s.w(54 + 2 * k, 0));
            }
            n.set(104 + 2 * k, 0);
            n.set(112 + 2 * k, nose);
            n.set(120 + 2 * k, 0);
            n.set(128 + 2 * k, nose);
        }
        n.0
    }

    // -----------------------------------------------------------------------------------------
    // Sprites

    /// Each `PICT` sheet a `spïn` of the plug-in's points to, with its mask, as an `rlëD` of the
    /// same ID: Nova prefers `rlëD`, and the TC's own sprites are `rlëD`.
    fn sprites(&mut self) -> Sprites {
        let mut s = Sprites {
            made: Vec::new(),
            used: BTreeSet::new(),
            grids: Vec::new(),
        };
        let mut spins: Vec<(i16, &Resource)> = self
            .all
            .iter()
            .filter(|((k, _), _)| *k == ty("spïn"))
            .map(|((_, id), r)| (*id, *r))
            .collect();
        spins.sort_by_key(|(id, _)| *id);
        let mut done = BTreeSet::new();
        let (mut unmasked, mut tc_masked, mut inverted) = (Vec::new(), Vec::new(), Vec::new());
        let (mut blank, mut copied) = (Vec::new(), Vec::new());
        for (id, r) in spins {
            let e = Ev(&r.data);
            let (sheet, mask) = (e.w(0, -1), e.w(2, -1));
            if done.contains(&sheet) {
                continue;
            }
            let Some(pict) = self.mine("PICT", sheet) else {
                continue; // the TC's own
            };
            done.insert(sheet);
            let img = match graphics::pict(&pict.data) {
                Ok(i) => i,
                Err(err) => {
                    self.notes.push(format!(
                        "spïn {id}: its sprites (PICT {sheet}) didn't read ({err}); kept as a PICT"
                    ));
                    continue;
                }
            };
            let own_mask = match self.mine("PICT", mask).map(|m| graphics::pict(&m.data)) {
                Some(Ok(m)) => Some(m),
                Some(Err(err)) => {
                    self.notes.push(format!(
                        "spïn {id}: its mask (PICT {mask}) didn't read ({err}); kept as PICTs"
                    ));
                    continue;
                }
                None => None,
            };
            let declared = [e.w(4, 0), e.w(6, 0), e.w(8, 0), e.w(10, 0)];
            let (fw, fh, tx, tyl) = grid(id, declared, (img.width, img.height));
            let [w, h, a, d] = declared;
            let as_declared = [w.max(0), h.max(0), a.max(1), d.max(1)].map(|v| v as usize);
            if as_declared != [fw, fh, tx, tyl] {
                self.notes.push(format!(
                    "spïn {id}: its frames ({a}×{d} of {w}×{h}) don't fit its sheet ({}×{}); \
                     taken as the sheet has them, {tx}×{tyl} of {fw}×{fh}",
                    img.width, img.height
                ));
                s.grids.push((
                    sheet,
                    r.data.get(4..12).map(<[u8]>::to_vec).unwrap_or_default(),
                    [fw, fh, tx, tyl].map(|v| v as i16),
                ));
            }
            let crop = |img: &Image| -> Vec<Image> {
                let mut frames = Vec::new();
                for row in 0..tyl {
                    for col in 0..tx {
                        frames.push(img.crop(col * fw, row * fh, fw, fh));
                    }
                }
                frames
            };
            // A mask that's one shade inside every frame marks nothing out (one is a blank
            // rectangle): the sprite's taken as if it had none.
            let own = own_mask.and_then(|m| {
                // A mask that's the sheet's own picture over again (or a copy of it) marks out the
                // sprite from its black background, which is made see-through: below 8, as the
                // sheets have it, or below 32 in a JPEG's noise.
                if same_picture(&img, &m) {
                    copied.push(id);
                    return Some(clear_below(&img, if noisy(&img) { 32 } else { 8 }));
                }
                if blank_mask(&m, (fw, fh, tx, tyl)) {
                    blank.push(id);
                    return None;
                }
                let (masked, inverse) = masked_either_way(&img, &m);
                if inverse {
                    inverted.push(id);
                }
                Some(masked)
            });
            let frames = match own {
                Some(masked) => crop(&masked),
                None => {
                    // The mask is the game's. The TC has it as the see-through part of its own
                    // sprite, which serves if the frames are the same; else black is taken as
                    // see-through.
                    let tc = self
                        .base
                        .get(ty("rlëD"), sheet)
                        .and_then(|r| graphics::sprite_frames(&r.data).ok())
                        .filter(|t| {
                            t.len() == tx * tyl && t.iter().all(|f| (f.width, f.height) == (fw, fh))
                        });
                    match tc {
                        Some(t) => {
                            tc_masked.push(id);
                            crop(&img)
                                .iter()
                                .zip(&t)
                                .map(|(f, m)| f.alpha_from(m))
                                .collect()
                        }
                        None => {
                            unmasked.push(id);
                            crop(&clear_below(&img, 8))
                        }
                    }
                }
            };
            let name = pict.name.clone();
            s.made.push((
                sheet,
                Resource {
                    kind: ty("rlëD"),
                    id: sheet,
                    name,
                    attributes: 0,
                    data: graphics::encode_rled(&frames),
                },
            ));
            s.used.insert(sheet);
            if self.mine("PICT", mask).is_some() {
                s.used.insert(mask);
            }
        }
        if !s.made.is_empty() {
            let ids: Vec<String> = s.made.iter().map(|(id, _)| id.to_string()).collect();
            self.notes.push(format!(
                "sprite sheets made rlëD (PICT sheet and mask -> rlëD of the sheet's ID): {}",
                ids.join(", ")
            ));
        }
        if !inverted.is_empty() {
            let ids: Vec<String> = inverted.iter().map(|id| id.to_string()).collect();
            self.notes.push(format!(
                "spïn {}: the mask is white where the sprite shows; taken that way",
                ids.join(", ")
            ));
        }
        if !copied.is_empty() {
            let ids: Vec<String> = copied.iter().map(|id| id.to_string()).collect();
            self.notes.push(format!(
                "spïn {}: the mask is the sprite's own picture again; its dark background taken \
                 as see-through",
                ids.join(", ")
            ));
        }
        if !blank.is_empty() {
            let ids: Vec<String> = blank.iter().map(|id| id.to_string()).collect();
            self.notes.push(format!(
                "spïn {}: the mask marks nothing out; taken as no mask",
                ids.join(", ")
            ));
        }
        if !tc_masked.is_empty() {
            let ids: Vec<String> = tc_masked.iter().map(|id| id.to_string()).collect();
            self.notes.push(format!(
                "spïn {}: no mask of the plug-in's own; the TC's sprite's taken",
                ids.join(", ")
            ));
        }
        if !unmasked.is_empty() {
            let ids: Vec<String> = unmasked.iter().map(|id| id.to_string()).collect();
            self.notes.push(format!(
                "spïn {}: no mask of the plug-in's own; black taken as see-through",
                ids.join(", ")
            ));
        }
        s
    }
}

/// A description with the fields Nova adds after the text, as the TCs write it: no graphic
/// (-1), no movie and no flags.
fn desc(d: &[u8]) -> Vec<u8> {
    let text = d.split(|&b| b == 0).next().unwrap_or(&[]);
    let mut out = text.to_vec();
    out.push(0);
    out.extend_from_slice(&[0xFF, 0xFF]);
    out.extend_from_slice(&[0; 34]);
    out
}

/// A Nova `dësc` (its text, then Graphic, MovieFile's 32 bytes and Flags) with the movie named and
/// its flags set; the name is cut to 31 bytes, as the field ends with a NUL.
fn movie_in_desc(mut d: Vec<u8>, file: &[u8], flags: u16) -> Vec<u8> {
    let end = d.iter().position(|&b| b == 0).unwrap_or_else(|| {
        d.push(0);
        d.len() - 1
    });
    if d.len() < end + 3 {
        d.truncate(end + 1);
        d.extend_from_slice(&[0xFF, 0xFF]);
    }
    d.resize(d.len().max(end + 37), 0);
    let name = &file[..file.len().min(31)];
    d[end + 3..end + 35].fill(0);
    d[end + 3..end + 3 + name.len()].copy_from_slice(name);
    d[end + 35..end + 37].copy_from_slice(&flags.to_be_bytes());
    d
}

/// A sheet with its mask, whichever way round the mask is. Nearly all EV and EV Override plug-ins
/// draw their masks white where the sprite shows (4,624 of the 4,799 sheets in the archive read
/// that way however it's judged), though QuickDraw's own masks are black there. So white shows,
/// unless black showing fits the sheet better on all three counts: it shows more of what differs
/// from black, and from the colour most of the sheet's edge has (some planets are drawn on white),
/// and what white would show is more nearly all one colour, as a background is. Each count alone
/// misreads some sheets: a white margin round a black sheet, a background of grey noise or near
/// black. Returns whether the mask was taken white-for-shown.
fn masked_either_way(img: &Image, mask: &Image) -> (Image, bool) {
    let mut inverse = mask.clone();
    for p in inverse.rgba.chunks_exact_mut(4) {
        for c in &mut p[..3] {
            *c = 255 - *c;
        }
    }
    let score = |m: &Image, bg: [u8; 3]| -> usize {
        m.rgba
            .chunks_exact(4)
            .zip(img.rgba.chunks_exact(4))
            .filter(|(o, i)| {
                let sprite = i[3] != 0 && i[..3].iter().zip(bg).any(|(&c, b)| c.abs_diff(b) >= 16);
                (o[3] != 0) == sprite
            })
            .count()
    };
    let (black, white) = (img.masked(mask), img.masked(&inverse));
    let black_fits = [[0; 3], edge_colour(img)]
        .into_iter()
        .all(|bg| score(&black, bg) >= score(&white, bg))
        && one_colour(&white) >= one_colour(&black);
    if black_fits {
        (black, false)
    } else {
        (white, true)
    }
}

/// How much (per thousand) of a picture's visible part is its one most common colour: all of it
/// when nothing's visible.
fn one_colour(img: &Image) -> usize {
    let mut count: HashMap<[u8; 3], usize> = HashMap::new();
    for p in img.rgba.chunks_exact(4).filter(|p| p[3] != 0) {
        *count.entry([p[0], p[1], p[2]]).or_default() += 1;
    }
    let seen: usize = count.values().sum();
    match count.values().max() {
        Some(&most) if seen > 0 => most * 1000 / seen,
        _ => 1000,
    }
}

/// The colour most of a picture's edge has (black for an empty one).
fn edge_colour(img: &Image) -> [u8; 3] {
    let (w, h) = (img.width, img.height);
    if w == 0 || h == 0 {
        return [0; 3];
    }
    let mut count: HashMap<[u8; 3], usize> = HashMap::new();
    let mut add = |x: usize, y: usize| {
        let o = (y * w + x) * 4;
        if img.rgba[o + 3] != 0 {
            *count
                .entry([img.rgba[o], img.rgba[o + 1], img.rgba[o + 2]])
                .or_default() += 1;
        }
    };
    for x in 0..w {
        add(x, 0);
        add(x, h - 1);
    }
    for y in 0..h {
        add(0, y);
        add(w - 1, y);
    }
    count
        .into_iter()
        .max_by_key(|&(c, n)| (n, std::cmp::Reverse(c)))
        .map_or([0; 3], |(c, _)| c)
}

/// Whether a mask marks nothing out: inside each frame (its edge aside, where one mask has a border
/// drawn) it's all one shade, shown or not as [`Image::masked`] reads it.
fn blank_mask(mask: &Image, (fw, fh, tx, ty): (usize, usize, usize, usize)) -> bool {
    if fw < 3 || fh < 3 {
        return false;
    }
    let shows = |x: usize, y: usize| {
        let o = (y * mask.width + x) * 4;
        match mask.rgba.get(o..o + 4) {
            Some(&[r, g, b, a]) if x < mask.width => {
                a != 0 && (r as u32 * 299 + g as u32 * 587 + b as u32 * 114) < 128_000
            }
            _ => false,
        }
    };
    (0..ty).all(|row| {
        (0..tx).all(|col| {
            let first = shows(col * fw + 1, row * fh + 1);
            (1..fh - 1).all(|y| (1..fw - 1).all(|x| shows(col * fw + x, row * fh + y) == first))
        })
    })
}

/// A sheet's frames, `(width, height, across, down)`: as its `spïn` declares them when they fit the
/// sheet. Plug-ins often have them wrong (a size or count left at 0 or 1000, or one of them out of
/// date), so else as the sheet plainly has them: the declared count across and down if the sheet
/// divides into it; the declared size if the sheet divides into that; for a ship or a weapon, 6×6
/// (EV's 36 frames) if the sheet divides into it; else the whole sheet as one frame.
fn grid(id: i16, declared: [i16; 4], sheet: (usize, usize)) -> (usize, usize, usize, usize) {
    let [w, h, across, down] = declared;
    let (sw, sh) = sheet;
    let (fw, fh) = (w.max(0) as usize, h.max(0) as usize);
    let (tx, ty) = (across.max(1) as usize, down.max(1) as usize);
    if fw > 0 && fh > 0 && fw * tx <= sw + fw && fh * ty <= sh + fh {
        return (fw, fh, tx, ty);
    }
    // At least 4 pixels a frame, and at most 64 frames a side.
    let fits = |a: usize, d: usize| {
        (1..=64).contains(&a)
            && (1..=64).contains(&d)
            && sw % a == 0
            && sh % d == 0
            && sw / a >= 4
            && sh / d >= 4
    };
    if across > 0 && down > 0 && fits(tx, ty) {
        return (sw / tx, sh / ty, tx, ty);
    }
    if fw > 0 && fh > 0 && sw % fw == 0 && sh % fh == 0 && fits(sw / fw, sh / fh) {
        return (fw, fh, sw / fw, sh / fh);
    }
    if matches!(id, 128..=191 | 200..=263) && fits(6, 6) {
        return (sw / 6, sh / 6, 6, 6);
    }
    (sw, sh, 1, 1)
}

/// Whether two pictures are the same, give or take a compressed picture's noise.
fn same_picture(a: &Image, b: &Image) -> bool {
    let diff: u64 = a
        .rgba
        .chunks_exact(4)
        .zip(b.rgba.chunks_exact(4))
        .map(|(p, q)| (0..3).map(|c| p[c].abs_diff(q[c]) as u64).sum::<u64>())
        .sum();
    (a.width, a.height) == (b.width, b.height) && diff < 18 * (a.width * a.height) as u64
}

/// Whether a picture has the noise of lossy compression in its black: at least 1 pixel in 100 just
/// short of black (its brightest channel 1 to 7), which 16-bit colour and the Mac's colour tables
/// can't make.
fn noisy(img: &Image) -> bool {
    let near = img
        .rgba
        .chunks_exact(4)
        .filter(|p| (1..8).contains(p[..3].iter().max().unwrap_or(&0)))
        .count();
    near * 100 >= img.width * img.height
}

/// A sheet without its mask: black (as the sheets' backgrounds are, every channel below `below`)
/// made see-through.
fn clear_below(img: &Image, below: u8) -> Image {
    let mut out = img.clone();
    for px in out.rgba.chunks_mut(4) {
        if px[..3].iter().all(|&c| c < below) {
            px[3] = 0;
        }
    }
    out
}

/// A `STR#` resource's strings.
fn str_list(d: &[u8]) -> Vec<Vec<u8>> {
    let mut out = Vec::new();
    if d.len() < 2 {
        return out;
    }
    let n = u16::from_be_bytes([d[0], d[1]]) as usize;
    let mut p = 2;
    for _ in 0..n {
        let Some(&len) = d.get(p) else { break };
        let Some(s) = d.get(p + 1..p + 1 + len as usize) else {
            break;
        };
        out.push(s.to_vec());
        p += 1 + len as usize;
    }
    out
}

/// An EV Override beam colour (-2 red to -10 cyan and blue) as Nova's beam and corona colours.
fn beam_colours(c: i16) -> (u32, u32) {
    match c {
        -3 => (0x008800, 0x00B800),
        -4 => (0x0000DD, 0x0000FF),
        -5 => (0x0099FF, 0x0099FF),
        -6 => (0xFF0099, 0xFF0099),
        -7 => (0xFFFF00, 0xFFFF00),
        -8 => (0xFF0099, 0xFF0000),
        -9 => (0xFFFF00, 0x00B800),
        -10 => (0x0099FF, 0x0000FF),
        _ => (0xFF0000, 0xFF0000),
    }
}

/// An outfit's function in Nova's terms: the mod types and values it becomes (jamming splits into
/// one per type), and mission bits it sets when bought.
fn outfit_mod(t: i16, v: i16, on_buy: &mut Vec<i16>) -> Vec<(i16, i16)> {
    match t {
        5 => vec![(5, v.saturating_mul(-6))],
        7 => vec![(7, scale(v, 9, 4))],
        8 => vec![(8, scale(v, 3, 2))],
        9 => vec![(9, v.saturating_mul(150))],
        10 => {
            let mut out = Vec::new();
            for k in 0..4 {
                if v & (0x10 << k) != 0 {
                    out.push((33 + k, 50));
                } else if v & (1 << k) != 0 {
                    out.push((33 + k, 13));
                }
            }
            out
        }
        15 => vec![(15, if v > 0 { v } else { 37 })],
        17 => vec![(17, 108)],
        18 => vec![(18, scale(v, 2, 3))],
        26 => {
            on_buy.push(v);
            Vec::new()
        }
        _ => vec![(t, v)],
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rounding_and_bits() {
        assert_eq!(scale(875, 3, 2), 1313);
        assert_eq!(scale(435, 9, 4), 979);
        assert_eq!(scale(4, 2, 3), 3);
        assert_eq!(ncb_test(&[100, 1001, -1]), "b100 & !b1");
        assert_eq!(ncb_set(&[5, 131, -1]), "b5 b131");
        assert_eq!(target("dësc", 2005), Some(("dësc", 13005)));
        assert_eq!(target("spïn", 300), Some(("spïn", 1000)));
        assert_eq!(target("spïn", 191), Some(("shän", 895)));
        assert_eq!(target("PICT", 6305), Some(("PICT", 6105)));
        assert_eq!(target("PICT", 6100), None);
    }

    #[test]
    fn an_evo_weapon() {
        // Needle Missiles: reload 40, duration 150, homing (2), seeking with 100% type I jamming.
        let mut d = vec![0u8; 52];
        for (o, v) in [
            (0, 40),
            (2, 150),
            (4, 12),
            (6, 18),
            (8, 2),
            (10, 875),
            (12, 12),
        ] {
            d[o..o + 2].copy_from_slice(&(v as i16).to_be_bytes());
        }
        d[30..32].copy_from_slice(&0xC106u16.to_be_bytes());
        let base = Base::default();
        let mut cx = Cx::new(Game::Override, HashMap::new(), &base);
        let n = Nv(cx.weapon(&Ev(&d), 140));
        assert_eq!(n.0.len(), 134);
        assert_eq!(
            (n.get(0), n.get(2), n.get(8), n.get(10)),
            (27, 100, 1, 1313)
        );
        assert_eq!(n.get(30) as u16, 0xC012);
        assert_eq!((n.get(94), n.get(88)), (100, 2));
    }

    fn res(kind: &str, id: i16, data: Vec<u8>) -> Resource {
        Resource {
            kind: ty(kind),
            id,
            name: Vec::new(),
            attributes: 0,
            data,
        }
    }

    fn patch(id: i16, text: &str) -> Resource {
        let mut d = vec![text.len() as u8];
        d.extend_from_slice(text.as_bytes());
        res("STR ", id, d)
    }

    fn list(id: i16, entries: &[&str]) -> Resource {
        let v: Vec<Vec<u8>> = entries.iter().map(|e| e.as_bytes().to_vec()).collect();
        res("STR#", id, encode_str_list(&v))
    }

    fn cx_string(
        files: &[ResourceFile],
        base: &Base,
        list: i16,
        patch: i16,
        id: i16,
    ) -> Option<Vec<u8>> {
        let all = files
            .iter()
            .flat_map(|f| &f.resources)
            .map(|r| ((r.kind, r.id), r))
            .collect();
        Cx::new(Game::Classic, all, base).string(list, patch, id)
    }

    #[test]
    fn strings() {
        assert_eq!(patched_entry(1002), Some((1000, 2)));
        assert_eq!(patched_entry(9401), Some((4003, 1)));
        assert_eq!(patched_entry(10003), Some((6999, 3)));
        assert_eq!(patched_entry(10012), Some((7000, 2)));
        assert_eq!(patched_entry(6005), None);
        assert_eq!(name_like(b"152".to_vec(), 152), None);
        assert_eq!(name_like(b"a\x03b".to_vec(), 130), None);

        // The TC: buoy list, ship 128 "Shuttlecraft" in comm, governments 143 and 144.
        let mut ship = Nv(vec![0; size_of("shïp")]);
        ship.text(1550, 32, b"Shuttlecraft");
        let mut g143 = Nv(vec![0; size_of("gövt")]);
        g143.text(52, 16, b"Confed");
        let mut g144 = Nv(vec![0; size_of("gövt")]);
        g144.text(52, 16, b"Rebel");
        let mut base = Base::default();
        base.add(&ResourceFile {
            resources: vec![
                list(1000, &["one"]),
                res("shïp", 128, ship.0),
                res("gövt", 143, g143.0),
                res("gövt", 144, g144.0),
            ],
            ..Default::default()
        });

        // The original game's lists, copied whole, rename nothing; a patch does.
        let mut gov = vec![""; 15];
        gov.push("Rebel"); // EV's list 6001, one off from 143 on
        let files = [ResourceFile {
            resources: vec![
                patch(1002, "Buoy three"),
                patch(10012, "Hello from 128"),
                patch(6005, "Disaster news"),
                list(5006, &["Shuttle"]),
                list(5001, &[""]),
                list(6001, &gov),
                patch(3700, "Long shuttle"),
            ],
            ..Default::default()
        }];
        let p = port(Game::Classic, &files, &base);
        let got = |kind: &str, id: i16| {
            p.files[0]
                .resources
                .iter()
                .find(|r| r.kind == ty(kind) && r.id == id)
                .map(|r| r.data.clone())
        };
        let buoys = str_list(&got("STR#", 1000).unwrap());
        assert_eq!(buoys, [&b"one"[..], b"", b"Buoy three"]);
        assert_eq!(str_list(&got("STR#", 7000).unwrap())[2], b"Hello from 128");
        assert!(got("STR ", 1002).is_none() && got("STR ", 6005).is_none());
        let ship = Nv(got("shïp", 128).unwrap());
        assert_eq!(ship.get_text(1550, 32), b"Shuttlecraft");
        assert_eq!(ship.get_text(1582, 128), b"Long shuttle");
        assert!(got("gövt", 143).is_none());
        let named = port(
            Game::Classic,
            &[ResourceFile {
                resources: vec![Resource {
                    name: b"Cenuro\0junk".to_vec(),
                    ..list(1100, &["x"])
                }],
                ..Default::default()
            }],
            &base,
        );
        assert_eq!(named.files[0].resources[0].name, b"Cenuro");
        assert_eq!(cx_string(&files, &base, 5001, 3600, 128), None);
        assert_eq!(cx_string(&files, &base, 6001, 4200, 143), None);
    }

    #[test]
    fn sprite_grids() {
        // As declared, when it fits.
        assert_eq!(grid(130, [48, 48, 6, 6], (288, 288)), (48, 48, 6, 6));
        // The declared count, where the size is out of date.
        assert_eq!(grid(154, [80, 80, 6, 6], (288, 288)), (48, 48, 6, 6));
        assert_eq!(grid(130, [142, 142, 6, 6], (834, 576)), (139, 96, 6, 6));
        // The declared size, where the count is wrong.
        assert_eq!(grid(154, [80, 80, 99, 93], (480, 480)), (80, 80, 6, 6));
        assert_eq!(grid(343, [32, 32, 6, 6], (32, 32)), (32, 32, 1, 1));
        // Nothing to go by: a ship's 6×6 where the sheet divides into it, else one frame.
        assert_eq!(grid(142, [0, 0, 1000, 1000], (192, 192)), (32, 32, 6, 6));
        assert_eq!(grid(154, [0, 0, 0, 0], (100, 100)), (100, 100, 1, 1));
        assert_eq!(grid(335, [48, 48, 56, 56], (56, 56)), (56, 56, 1, 1));
    }

    #[test]
    fn blank_masks() {
        // Two 4×4 frames, white with a black border; then one with a black pixel inside.
        let mut mask = Image::new(8, 4);
        for (i, px) in mask.rgba.chunks_exact_mut(4).enumerate() {
            let (x, y) = (i % 8, i / 8);
            let edge = x % 4 == 0 || x % 4 == 3 || y == 0 || y == 3;
            px.copy_from_slice(if edge { &[0, 0, 0, 255] } else { &[255; 4] });
        }
        assert!(blank_mask(&mask, (4, 4, 2, 1)));
        mask.rgba[(8 + 5) * 4..(8 + 5) * 4 + 3].copy_from_slice(&[0, 0, 0]);
        assert!(!blank_mask(&mask, (4, 4, 2, 1)));

        // A mask that's the sheet again; then one that isn't.
        let mut other = mask.clone();
        assert!(same_picture(&mask, &other));
        other.rgba[..16].fill(255);
        other.rgba[16..32].fill(0);
        assert!(!same_picture(&mask, &other));
    }

    /// A picture framed at -1,-1 (a drawing program's border) is drawn again at 0,0; one at 0,0
    /// stays as it is.
    #[test]
    fn pictures_framed_above_zero_redrawn() {
        let picture = |top: i16, left: i16| {
            let mut d = vec![0, 0];
            for v in [top, left, top + 3, left + 4] {
                d.extend(v.to_be_bytes());
            }
            d.extend([0x00, 0x11, 0x02, 0xFF, 0x0C, 0x00]);
            d.extend([0; 24]);
            d.extend([0x00, 0x1A, 0xFF, 0xFF, 0, 0, 0, 0]);
            d.extend([0x00, 0x31]);
            for v in [top, left, top + 3, left + 4] {
                d.extend(v.to_be_bytes());
            }
            d.extend([0x00, 0xFF]);
            d
        };
        let files = vec![ResourceFile {
            resources: vec![
                res("PICT", 8100, picture(-1, -1)),
                res("PICT", 8101, picture(0, 0)),
            ],
            ..Default::default()
        }];
        let out = port(Game::Classic, &files, &Base::default());
        let get = |id: i16| {
            out.files[0]
                .resources
                .iter()
                .find(|r| r.kind == ty("PICT") && r.id == id)
                .unwrap()
                .data
                .clone()
        };
        let redrawn = get(8100);
        assert_eq!(&redrawn[2..10], &[0, 0, 0, 0, 0, 3, 0, 4]);
        let img = graphics::pict(&redrawn).unwrap();
        assert_eq!(img, graphics::pict(&picture(-1, -1)).unwrap());
        assert_eq!(get(8101), picture(0, 0));
        // A clip region past the frame, before the shape: cut to the frame, nothing else changed.
        let mut tall = picture(0, 0);
        let at = tall.len() - 12;
        tall.splice(at..at, [0x00, 0x01, 0x00, 0x0A, 0, 0, 0, 0, 1, 0, 0, 4]);
        let files = vec![ResourceFile {
            resources: vec![res("PICT", 8102, tall.clone())],
            ..Default::default()
        }];
        let cut = port(Game::Classic, &files, &Base::default());
        let data = &cut.files[0].resources[0].data;
        assert_eq!(&data[at + 4..at + 12], &[0, 0, 0, 0, 0, 3, 0, 4]);
        assert_eq!(
            (&data[..at + 4], &data[at + 12..]),
            (&tall[..at + 4], &tall[at + 12..])
        );
        assert!(
            cut.notes
                .iter()
                .any(|n| n.contains("clip regions cut") && n.ends_with("PICT 8102"))
        );
        assert!(
            out.notes
                .iter()
                .any(|n| n.contains("PICT 8100 (framed at -1,-1)")),
            "{:?}",
            out.notes
        );
    }

    /// A mask black where the sprite shows, QuickDraw's way, is read that way on a black sheet and
    /// on a white one (as some planets are drawn), where the pixels that aren't white are the
    /// sprite.
    #[test]
    fn mask_reading_on_white() {
        let sheet = |bg: [u8; 4]| {
            let mut img = Image::new(8, 8);
            for (k, p) in img.rgba.chunks_exact_mut(4).enumerate() {
                let inside = (1..7).contains(&(k % 8)) && (1..7).contains(&(k / 8));
                p.copy_from_slice(if inside { &[200, 40, 40, 255] } else { &bg });
            }
            img
        };
        // QuickDraw's way: black where the sprite shows.
        let mut mask = Image::new(8, 8);
        for (k, p) in mask.rgba.chunks_exact_mut(4).enumerate() {
            let inside = (1..7).contains(&(k % 8)) && (1..7).contains(&(k / 8));
            p.copy_from_slice(if inside {
                &[0, 0, 0, 255]
            } else {
                &[255, 255, 255, 255]
            });
        }
        for bg in [[0, 0, 0, 255], [255, 255, 255, 255]] {
            let (masked, inverse) = masked_either_way(&sheet(bg), &mask);
            assert!(!inverse, "{bg:?}");
            assert_eq!(&masked.rgba[(9 * 4) + 3], &255);
            assert_eq!(&masked.rgba[3], &0);
        }
        assert_eq!(edge_colour(&sheet([255, 255, 255, 255])), [255, 255, 255]);
    }

    /// A black sheet with a white margin a pixel wide, a little bigger than its mask, which is
    /// white where the sprite shows (as 1121's and 742's ships are): the margin doesn't make white
    /// its background, so the mask's read white-for-shown.
    #[test]
    fn mask_reading_with_white_margin() {
        let mut sheet = Image::new(10, 10);
        for (k, p) in sheet.rgba.chunks_exact_mut(4).enumerate() {
            let (x, y) = (k % 10, k / 10);
            p.copy_from_slice(if x == 0 || y == 0 || x == 9 || y == 9 {
                &[255, 255, 255, 255]
            } else if (4..6).contains(&x) && (4..6).contains(&y) {
                &[200, 40, 40, 255]
            } else {
                &[0, 0, 0, 255]
            });
        }
        let mut mask = Image::new(8, 8);
        for (k, p) in mask.rgba.chunks_exact_mut(4).enumerate() {
            let inside = (4..6).contains(&(k % 8)) && (4..6).contains(&(k / 8));
            p.copy_from_slice(if inside {
                &[255, 255, 255, 255]
            } else {
                &[0, 0, 0, 255]
            });
        }
        assert_eq!(edge_colour(&sheet), [255, 255, 255]);
        let (masked, inverse) = masked_either_way(&sheet, &mask);
        assert!(inverse);
        let shown: Vec<usize> = (0..100).filter(|k| masked.rgba[k * 4 + 3] != 0).collect();
        assert_eq!(shown, vec![44, 45, 54, 55]);
    }

    /// A ship's sheet whose `spïn` declares no frames: cut into EV's 6×6, and its `shän` says so.
    #[test]
    fn sprite_grid_put_right() {
        let mut spin = Vec::new();
        for v in [1052i16, -1, 0, 0, 0, 0] {
            spin.extend(v.to_be_bytes());
        }
        // A 24×24 picture painted red.
        let mut pict = vec![0, 0];
        for v in [0i16, 0, 24, 24] {
            pict.extend(v.to_be_bytes());
        }
        pict.extend([0x00, 0x11, 0x02, 0xFF, 0x0C, 0x00]);
        pict.extend([0; 24]);
        pict.extend([0x00, 0x1A, 0xFF, 0xFF, 0, 0, 0, 0]);
        pict.extend([0x00, 0x31, 0, 0, 0, 0, 0, 24, 0, 24, 0x00, 0xFF]);
        let files = vec![ResourceFile {
            resources: vec![res("spïn", 154, spin), res("PICT", 1052, pict)],
            ..Default::default()
        }];
        let base = Base::default();
        let out = port(Game::Classic, &files, &base);
        let get = |k: &str, id: i16| {
            out.files[0]
                .resources
                .iter()
                .find(|r| r.kind == ty(k) && r.id == id)
        };
        let frames = graphics::sprite_frames(&get("rlëD", 1052).unwrap().data).unwrap();
        assert_eq!(
            (frames.len(), frames[0].width, frames[0].height),
            (36, 4, 4)
        );
        let shan = Nv(get("shän", ship_ref(154)).unwrap().data.clone());
        assert_eq!((shan.get(6), shan.get(8), shan.get(52)), (4, 4, 36));
        assert!(
            out.notes
                .iter()
                .any(|n| n.contains("taken as the sheet has them, 6×6 of 4×4"))
        );
    }

    /// Sprites whose sheets are nowhere: the TC's own kept, unused ones left out, the rest noted.
    #[test]
    fn evo_hails_year_movies_and_decoys() {
        let words = |v: &[i16]| v.iter().flat_map(|w| w.to_be_bytes()).collect::<Vec<u8>>();
        let named = |kind: &str, id: i16, name: &str, data: Vec<u8>| Resource {
            name: name.as_bytes().to_vec(),
            ..res(kind, id, data)
        };
        let mut chr = vec![7u8; 362];
        chr[312..314].copy_from_slice(&2148i16.to_be_bytes());
        let mut base = Base::default();
        base.add(&ResourceFile {
            resources: vec![
                res("chär", 128, chr.clone()),
                named("dësc", 5037, "TC's", desc(b"The TC's briefing")),
            ],
            ..Default::default()
        });
        // a dude: AIType, 4 ships, 4 chances, govt, booty, then InfoTypes
        let dude = |info: i16| {
            let mut v = vec![1, 128, 128, 128, 128, 25, 25, 25, 25, -1, 0, info];
            v.extend([-1; 4]);
            words(&v)
        };
        let mut weap = vec![0u8; 52];
        weap[28..30].copy_from_slice(&0x00A1u16.to_be_bytes());
        let files = vec![ResourceFile {
            resources: vec![
                res("düde", 128, dude(4637)),
                res("düde", 129, dude(7000)),
                res("düde", 130, dude(-1)),
                res("düde", 131, dude(1101)),
                res("yëä®", 128, words(&[261])),
                res("dësc", 7022, b"Destroyed\0".to_vec()),
                named("dëqt", 7022, "b5destroyed.mov", words(&[0])),
                named("dëqt", 5037, "b5destroyed", words(&[1])),
                named("dëqt", 5336, "theEnd.mov", words(&[2])),
                res("dëqt", 169, words(&[0])),
                res("wëap", 140, weap),
            ],
            ..Default::default()
        }];
        let out = port(Game::Override, &files, &base);
        let get = |k: &str, id: i16| {
            out.files[0]
                .resources
                .iter()
                .find(|r| r.kind == ty(k) && r.id == id)
                .unwrap_or_else(|| panic!("{k} {id}"))
        };
        let info = |id| Nv(get("düde", id).data.clone()).get(6) as u16;
        assert_eq!(
            [info(128), info(129), info(130), info(131)],
            [0x427D, 0x7000, 0x8000, 0x1000]
        );
        // the TC's chär with the year: 1998 + 261
        let mut want = chr;
        want[312..314].copy_from_slice(&2259i16.to_be_bytes());
        assert_eq!(get("chär", 128).data, want);
        // each dësc: its text, Graphic -1, MovieFile, Flags
        let movie = |text: &[u8], file: &[u8], flags: u16| {
            let mut d = desc(text);
            let at = text.len() + 3;
            d[at..at + file.len()].copy_from_slice(file);
            d[at + 32..at + 34].copy_from_slice(&flags.to_be_bytes());
            d
        };
        assert_eq!(
            get("dësc", 7022).data,
            movie(b"Destroyed", b"b5destroyed.mov", 0)
        );
        assert_eq!(
            get("dësc", 5037).data,
            movie(b"The TC's briefing", b"b5destroyed.mov", 1)
        );
        assert_eq!(get("dësc", 5037).name, b"TC's");
        assert_eq!(get("dësc", 5336).data, movie(b"", b"theEnd.mov", 0));
        assert_eq!(Nv(get("wëap", 140).data.clone()).get(28) as u16, 0x0001);
        let notes = out.notes.join("\n");
        for n in [
            "yëä® 128: a new pilot starts in 2259",
            "dëqt 7022: b5destroyed.mov plays before the text",
            "dëqt 5037: b5destroyed.mov plays after the text",
            "dëqt 5336: theEnd.mov plays before the text (EV Override played it instead",
            "neither the plug-in nor the TC has dësc 5336",
            "left out, as Nova has no use for them: dëqt 1",
            "made plain shots (their flag is Nova's \"passes through shields\"): wëap 140",
            "can't be targeted by point defense\"): wëap 140",
        ] {
            assert!(notes.contains(n), "{n}\n{notes}");
        }
        // EV never read yëä®, and its weapons' 0x0080 stays
        let out = port(Game::Classic, &files, &base);
        assert!(!out.files[0].resources.iter().any(|r| r.kind == ty("chär")));
        let weap = out.files[0]
            .resources
            .iter()
            .find(|r| r.kind == ty("wëap"))
            .unwrap();
        assert_eq!(Nv(weap.data.clone()).get(28) as u16, 0x0081);
    }

    #[test]
    fn own_status_panel_laid_out_as_ev() {
        let mut tc = vec![0u8; 166];
        tc[..4].copy_from_slice(&[0, 0, 0xFF, 0]);
        tc[8..16].copy_from_slice(&[0, 4, 0, 5, 0, 188, 0, 189]);
        tc[96..110].copy_from_slice(b"Sillycon Plain");
        tc[164..166].copy_from_slice(&128i16.to_be_bytes());
        let mut base = Base::default();
        base.add(&ResourceFile {
            resources: vec![Resource {
                name: b"Status".to_vec(),
                ..res("ïntf", 128, tc.clone())
            }],
            ..Default::default()
        });
        let panel = |w, h| graphics::encode_pict(&Image::new(w, h)).unwrap();
        let ported = |w, h| {
            let files = vec![
                ResourceFile::default(),
                ResourceFile {
                    resources: vec![res("PICT", 128, panel(w, h))],
                    ..Default::default()
                },
                // another panel to choose instead
                ResourceFile {
                    resources: vec![res("PICT", 128, panel(144, 480))],
                    ..Default::default()
                },
            ];
            port(Game::Override, &files, &base)
        };
        let out = ported(145, 482);
        let intf = out.files[1]
            .resources
            .iter()
            .find(|r| r.kind == ty("ïntf"))
            .unwrap();
        assert_eq!((intf.id, intf.name.as_slice()), (128, &b"Status"[..]));
        let n = Nv(intf.data.clone());
        let rect = |o: usize| [0, 2, 4, 6].map(|k: usize| n.get(o + k));
        assert_eq!(rect(8), [4, 5, 138, 139]);
        assert_eq!(rect(36), [0, 0, 0, 0]);
        assert_eq!(rect(88), [387, 5, 476, 139]);
        // the TC's colours, font and background stay
        assert_eq!(intf.data[..8], tc[..8]);
        assert_eq!(intf.data[96..], tc[96..]);
        assert!(
            out.notes
                .join("\n")
                .contains("status panel (PICT 128, 144×480, 145×482)")
        );
        // each file with a panel has it, and only those
        let with = |out: &Ported| {
            out.files
                .iter()
                .map(|f| f.resources.iter().any(|r| r.kind == ty("ïntf")))
                .collect::<Vec<_>>()
        };
        assert_eq!(with(&out), [false, true, true]);
        // a PICT 128 that isn't a panel gets none
        assert_eq!(with(&ported(96, 96)), [false, false, true]);
    }

    #[test]
    fn missing_sheets() {
        let words = |v: &[i16]| v.iter().flat_map(|w| w.to_be_bytes()).collect::<Vec<u8>>();
        let mut base = Base::default();
        base.add(&ResourceFile {
            resources: vec![
                res("shän", 128, words(&[1000, 1001, 1, 48, 48])),
                res("rlëD", 1000, Vec::new()),
                res("spïn", 900, words(&[8005, 8006, 0, 0, 1, 1])),
                res("shïp", 156, vec![0; 1860]),
                res("spïn", 1000, words(&[2000, 2041, 80, 75, 1, 1])),
                res("rlëD", 2000, words(&[80, 75, 16, 0, 1, 0, 0, 0])),
            ],
            ..Default::default()
        });
        let spin = |s: i16, m: i16| words(&[s, m, 32, 32, 1, 1]);
        let files = vec![ResourceFile {
            resources: vec![
                // the original game's ship 128, whose sheets the TC renumbered
                res("spïn", 128, spin(129, 130)),
                // another plug-in's sheets, for the TC's ship 156
                res("spïn", 156, spin(1114, 1115)),
                // junk in a slot no ship uses
                res("spïn", 157, spin(0, 0)),
                // just as the TC has it
                res("spïn", 900, words(&[8005, 8006, 0, 0, 1, 1])),
                // a planet: the TC's one-frame sheet, taken as 4×6 frames
                res("spïn", 300, words(&[2000, 2001, 80, 75, 4, 6])),
            ],
            ..Default::default()
        }];
        let out = port(Game::Classic, &files, &base);
        let has = |k: &str, id: i16| {
            out.files[0]
                .resources
                .iter()
                .any(|r| r.kind == ty(k) && r.id == id)
        };
        assert!(!has("shän", 128) && !has("shän", 157));
        assert!(has("shän", 156) && has("spïn", 900));
        let notes = out.notes.join("\n");
        assert!(
            notes.contains("the TC's own sprites kept where")
                && notes.contains("shän 128 (129/130)")
        );
        assert!(
            notes.contains("left out, as nothing uses them") && notes.contains("shän 157 (0/0)")
        );
        assert!(notes.contains("sprites missing: shän 156 (1114/1115)"));
        assert!(!notes.contains("spïn 900"));
        let planet = out.files[0]
            .resources
            .iter()
            .find(|r| r.kind == ty("spïn") && r.id == 1000)
            .unwrap();
        assert_eq!(planet.data, words(&[2000, 2001, 80, 75, 1, 1]));
        assert!(
            notes.contains("frames fitted to the TC's sheets")
                && notes.contains("spïn 1000 (4×6 of 80×75 -> 1×1 of 80×75)")
        );
    }
}
