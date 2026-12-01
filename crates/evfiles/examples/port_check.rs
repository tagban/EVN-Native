//! How closely the porter matches a TC: ports the raw EV or EV Override plug-ins that
//! `evn-convert --keep-unported` wrote, and compares each record that replaces one of the TC's with
//! the TC's own, word by word. Of the copies of a record (many plug-ins carry the original game's
//! records, some changed), the one closest to the TC's counts, as that is the unchanged original.
//!
//!     cargo run --release -p evfiles --example port_check -- <unported>/<evo|ev> "<TC>/Nova Files" [type]

use evfiles::nova::DATA_TYPES;
use evfiles::plugin::Game;
use evfiles::port::{self, Base};
use evfiles::{OsType, ResourceFile, graphics, rez};
use std::collections::{BTreeMap, HashMap};
use std::path::Path;

fn rez_files(dir: &Path) -> Vec<ResourceFile> {
    let mut paths: Vec<_> = std::fs::read_dir(dir)
        .map(|r| r.flatten().map(|e| e.path()).collect())
        .unwrap_or_default();
    paths.sort();
    paths
        .iter()
        .filter(|p| p.extension().is_some_and(|e| e == "rez"))
        .filter_map(|p| rez::read(&std::fs::read(p).ok()?).ok())
        .collect()
}

/// Of a type: records, exact ones, words agreeing, words; and by offset, the records that differ
/// there: (ID, ours, the TC's).
type Stats = (
    usize,
    usize,
    usize,
    usize,
    BTreeMap<usize, Vec<(i16, i16, i16)>>,
);

fn pixels(tc: &[u8], ours: &[u8]) -> (usize, usize) {
    let (Ok(a), Ok(b)) = (graphics::sprite_frames(tc), graphics::sprite_frames(ours)) else {
        return (0, 1);
    };
    let total: usize = a.iter().map(|f| f.width * f.height).sum();
    // The EV Override TC pads frames to squares: compare ours centred in the TC's.
    let b: Vec<graphics::Image> = if a.len() == b.len()
        && b[0].width <= a[0].width
        && b[0].height <= a[0].height
        && (b[0].width, b[0].height) != (a[0].width, a[0].height)
    {
        let (dx, dy) = (
            (a[0].width - b[0].width) / 2,
            (a[0].height - b[0].height) / 2,
        );
        b.iter()
            .map(|f| {
                let mut g = graphics::Image::new(a[0].width, a[0].height);
                for y in 0..f.height {
                    for x in 0..f.width {
                        let o = 4 * ((y + dy) * g.width + x + dx);
                        g.rgba[o..o + 4].copy_from_slice(&f.rgba[4 * (y * f.width + x)..][..4]);
                    }
                }
                g
            })
            .collect()
    } else {
        b
    };
    if a.len() != b.len()
        || a.iter()
            .zip(&b)
            .any(|(x, y)| (x.width, x.height) != (y.width, y.height))
    {
        if std::env::var("SHOW").is_ok_and(|s| s == "rled") {
            println!(
                "  rlëD shape: TC {}×{}×{} ours {}×{}×{}",
                a.len(),
                a[0].width,
                a[0].height,
                b.len(),
                b[0].width,
                b[0].height
            );
        }
        return (0, total.max(1));
    }
    let mut same = 0;
    for (x, y) in a.iter().zip(&b) {
        for (p, q) in x.rgba.chunks_exact(4).zip(y.rgba.chunks_exact(4)) {
            let ok = if p[3] == 0 || q[3] == 0 {
                p[3] == q[3]
            } else {
                (0..3).all(|c| (p[c] >> 3).abs_diff(q[c] >> 3) <= 1)
            };
            same += ok as usize;
        }
    }
    (same, total.max(1))
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let (src, tc) = (Path::new(&args[1]), Path::new(&args[2]));
    let only = args.get(3).cloned();
    let game = if src.ends_with("ev") {
        Game::Classic
    } else {
        Game::Override
    };
    let mut base = Base::default();
    let mut tcr: HashMap<(OsType, i16), (Vec<u8>, Vec<u8>)> = HashMap::new();
    for f in rez_files(tc) {
        base.add(&f);
        for r in f.resources {
            tcr.insert((r.kind, r.id), (r.name, r.data));
        }
    }
    let data: Vec<OsType> = DATA_TYPES
        .iter()
        .map(|(t, _)| OsType::parse(t).unwrap())
        .chain([OsType::parse("rlëD").unwrap()])
        .collect();
    // (type, id) -> best copy: (matching words, total words, ported data)
    let mut best: BTreeMap<(OsType, i16), (usize, usize, Vec<u8>)> = BTreeMap::new();
    let mut notes: BTreeMap<String, usize> = BTreeMap::new();
    let mut plugs: Vec<_> = std::fs::read_dir(src)
        .unwrap()
        .flatten()
        .map(|e| e.path())
        .collect();
    plugs.sort();
    for dir in &plugs {
        let only = std::env::var("ONLY").ok();
        if only.is_some_and(|o| dir.file_name().is_some_and(|n| n != o.as_str())) {
            continue;
        }
        let files = rez_files(dir);
        if files.is_empty() {
            continue;
        }
        let p = port::port(game, &files, &base);
        for n in &p.notes {
            if std::env::var("SHOW").is_ok_and(|s| n.contains(&s)) {
                println!("{}: {n}", dir.display());
            }
            let key: String = match n.split_once(": ") {
                Some((_, rest)) if rest.contains('(') || rest.contains(';') => rest
                    .chars()
                    .filter(|c| !c.is_ascii_digit() && *c != ',')
                    .collect(),
                _ => n
                    .split(':')
                    .next()
                    .unwrap_or("")
                    .chars()
                    .filter(|c| !c.is_ascii_digit())
                    .collect(),
            };
            *notes.entry(key).or_default() += 1;
        }
        for f in p.files {
            for r in f.resources {
                if !data.contains(&r.kind) {
                    continue;
                }
                let Some((tname, tdata)) = tcr.get(&(r.kind, r.id)) else {
                    continue;
                };
                if tname.trim_ascii() != r.name.trim_ascii()
                    && r.kind != OsType::parse("rlëD").unwrap()
                {
                    continue;
                }
                // Sprites: pixels agreeing (both see-through, or both shown in the same colour to
                // within a step of 16-bit colour), of all the TC's.
                let (same, words) = if r.kind == OsType::parse("rlëD").unwrap() {
                    pixels(tdata, &r.data)
                } else {
                    let n = tdata.len().min(r.data.len()) / 2;
                    let same = (0..n)
                        .filter(|&k| tdata[2 * k..2 * k + 2] == r.data[2 * k..2 * k + 2])
                        .count();
                    (same, tdata.len() / 2)
                };
                let e = best.entry((r.kind, r.id)).or_insert((0, words, Vec::new()));
                if same > e.0 || e.2.is_empty() {
                    *e = (same, words, r.data);
                }
            }
        }
    }
    let mut by: BTreeMap<OsType, Stats> = BTreeMap::new();
    for ((k, id), (same, words, d)) in &best {
        let t = &tcr[&(*k, *id)].1;
        let e = by.entry(*k).or_default();
        e.0 += 1;
        e.1 += (same == words && (d.len() == t.len() || *k == OsType::parse("rlëD").unwrap()))
            as usize;
        e.2 += same;
        e.3 += words;
        if *k == OsType::parse("rlëD").unwrap() {
            if std::env::var("SHOW").is_ok_and(|s| s == "rled-ids") {
                println!(
                    "  rlëD {id}: {same}/{words} = {:.1}%",
                    100.0 * *same as f64 / *words as f64
                );
            }
            if let Ok(dir) = std::env::var("DUMP") {
                // The first frames of the TC's sprite above ours, on grey.
                if let (Ok(a), Ok(b)) = (graphics::sprite_frames(t), graphics::sprite_frames(d)) {
                    let n = a.len().min(b.len()).min(9);
                    let fw = a[0].width.max(b[0].width);
                    let fh = a[0].height + b[0].height;
                    let mut sheet = graphics::Image::new(fw * n, fh);
                    for i in 0..sheet.width * sheet.height {
                        sheet.rgba[4 * i..4 * i + 4].copy_from_slice(&[96, 96, 96, 255]);
                    }
                    for k in 0..n {
                        for (img, y0) in [(&a[k], 0), (&b[k], a[0].height)] {
                            for y in 0..img.height {
                                for x in 0..img.width {
                                    let p = &img.rgba[4 * (y * img.width + x)..][..4];
                                    if p[3] != 0 {
                                        let o = 4 * ((y0 + y) * sheet.width + k * fw + x);
                                        sheet.rgba[o..o + 4].copy_from_slice(p);
                                    }
                                }
                            }
                        }
                    }
                    let _ = std::fs::write(format!("{dir}/{id}.png"), sheet.png());
                }
            }
            continue;
        }
        for o in (0..t.len().min(d.len()) - 1).step_by(2) {
            if t[o..o + 2] != d[o..o + 2] {
                let v = |x: &[u8]| i16::from_be_bytes([x[o], x[o + 1]]);
                e.4.entry(o).or_default().push((*id, v(d), v(t)));
            }
        }
    }
    for (k, (n, exact, same, words, offs)) in &by {
        if only.as_deref().is_some_and(|o| o != k.text()) {
            continue;
        }
        println!(
            "{k}: {n} records, {exact} exact, {:.1}% of words agree",
            100.0 * *same as f64 / (*words).max(1) as f64
        );
        let mut worst: Vec<_> = offs.iter().collect();
        worst.sort_by_key(|(o, v)| (std::cmp::Reverse(v.len()), **o));
        for (o, v) in worst.iter().take(if only.is_some() { 40 } else { 8 }) {
            let eg: Vec<String> = v
                .iter()
                .take(5)
                .map(|(id, a, b)| format!("{id}:{a}->{b}"))
                .collect();
            println!(
                "    @{o:<5} {:3} differ  (ours->TC's) {}",
                v.len(),
                eg.join(" ")
            );
        }
    }
    for (k, n) in &notes {
        println!("note x{n}: {k}");
    }
}
