//! Decodes one `PICT` from a resource file and writes it as PNG: `pict_png <file.rez> <id> <out.png>`.
use evfiles::{OsType, graphics, rez};

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let rf = rez::read(&std::fs::read(&a[1]).unwrap()).unwrap();
    let id: i16 = a[2].parse().unwrap();
    let r = rf
        .get(OsType::parse("PICT").unwrap(), id)
        .expect("no such PICT");
    match graphics::pict(&r.data) {
        Ok(img) => {
            let (mut dark, mut shown) = (0, 0);
            for p in img.rgba.chunks_exact(4) {
                if p[3] != 0 {
                    shown += 1;
                    dark += (p[0] < 40 && p[1] < 40 && p[2] < 40) as usize;
                }
            }
            println!(
                "{}×{}: {shown} shown, {dark} near-black; {} bytes, version word {:02x}{:02x} {:02x}{:02x}",
                img.width,
                img.height,
                r.data.len(),
                r.data[10],
                r.data[11],
                r.data[12],
                r.data[13]
            );
            std::fs::write(&a[3], img.png()).unwrap();
        }
        Err(e) => println!("didn't read: {e}"),
    }
}
