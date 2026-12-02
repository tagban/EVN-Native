#!/usr/bin/env python3
"""Extract the sprites the evedit.net mockups use, from your own copy of EV Nova.

Reads the 16-bit sprites (rlëD) in EV Nova's `Nova Files` and writes PNGs to generated/site-art/,
which git ignores: the game's art never enters the repository. Ships are written as one strip of
rotation frames (frame 0 points north, then clockwise); planets and stations as single frames.

The EV Override and EV Classic total conversions give their games' tabs a look of their own: their
own ships (written as ship-evo-<name>.png and ship-ev-<name>.png), each one's backdrop scene
(PICT 8200), and the button font both ship, Sillycon (their cölr 128 names it).

    python3 site/design/extract_art.py ["<EV Nova folder>" ["<EV Override for Nova folder>" ["<EV Classic for Nova folder>"]]]

The real site's build will do the same from the downloads on the mirror, into one folder that can be
swapped out.
"""
import glob
import hashlib
import json
import os
import re
import shutil
import struct
import sys
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
from nova_types import read_rez  # noqa: E402  (the .rez reader the type tables already use)

GAME = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'inputs', 'ce-full', 'extracted', 'EV Nova')
OUT = os.path.join(ROOT, 'generated', 'site-art')
# game tab: its total conversion's folder (the ones download.escape-velocity.games serves)
TCS = {
    'evo': sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'inputs', 'tcs', 'evo', 'EV Override for Nova'),
    'ev': sys.argv[3] if len(sys.argv) > 3 else os.path.join(ROOT, 'inputs', 'tcs', 'ev-classic', 'EV Classic for Nova'),
}
SCENE = 8200   # a 640x480 scene with no logo (8000, the main menu, and 131, the splash, carry the logos)
# name: shïp ID in that TC, as with SHIPS. Cap'n Hector flies the Helian (143) in EVO and the Rapier
# (136) in EV, as the EV wiki's Hector page says (evnova.miraheze.org/wiki/Hector; data/hector.json).
TC_SHIPS = {
    'evo': {'ue-fighter': 130, 'ue-destroyer': 131, 'ue-carrier': 132, 'voinian-frigate': 135, 'voinian-cruiser': 136,
            'voinian-dreadnought': 139, 'krait': 141, 'turncoat': 142, 'helian': 143, 'ue-cruiser': 144,
            'crescent-warship': 151, 'igazra': 154, 'azdgari-warship': 155, 'lazira': 173},
    'ev': {'shuttlecraft': 128, 'bulk-freighter': 130, 'confederate-frigate': 133, 'confederate-cruiser': 134, 'rapier': 136,
           'lightning': 137, 'luxury-liner': 140, 'rebel-cruiser': 142, 'kestrel': 143, 'manta': 144,
           'corvette': 146, 'alien-fighter': 149, 'alien-cruiser': 150},
}

# name: shïp ID (its shän gives the sprite and the frames per turn)
SHIPS = {
    'shuttle': 128, 'leviathan': 131, 'pegasus': 132, 'starbridge': 133, 'starliner': 134, 'lightning': 135,
    'valkyrie': 137, 'argosy': 138, 'fed-carrier': 143, 'manticore': 146, 'aurora-cruiser': 154,
    'firebird': 155, 'phoenix': 156, 'thunderhead': 157, 'arachnid': 158, 'dragon': 159, 'cambrian': 160,
    'manta': 161, 'scarab': 162, 'raven': 164, 'viper': 167, 'wraith': 168, 'vellos-arrow': 174,
    'krypt-pod': 176, 'zephyr': 186,
}
# name: rlëD ID, single frame (stellar objects are spïn 1000+n, rlëD 2000+n)
# Each plug-in's own picture (spec.md), for the mockups. The converter writes them: index.json's
# `picture` on each item, the PNG in generated/plugins/pictures. Where it hasn't yet, these stand-ins,
# made by its rules (longest side at most 128, never enlarged; a ship's sprite is its first frame,
# trimmed), fill in for three samples. id: (file, type, resource, frame, of).
CONVERTED = os.path.join(ROOT, 'generated', 'plugins')
SAMPLE_PICS = {
    '1891': ('1891_*.evn', 'PICT', 5672, None, 'shipyard'),   # PlugPack V18: a new ship's shipyard picture
    '3216': ('3216_*.evn', 'rlëD', 2000, 0, 'planet'),        # NeoPlanets: its first planet
    '1908': ('1908_*.evn', 'rlëD', 1998, 0, 'ship'),          # Polycon EV: its one new ship's sprite
}
PIC_MAX = 128

# The home page's banner shows one game per visit, in turn: that game's own planets, moons and
# stations (rlëD IDs: Nova's own, and each TC's), some of its ships, and its beam weapons (wëap IDs),
# whose colour, length and width it reads from the data. Written to generated/site-art/era/.
ERAS = {
    'ev': {'name': 'Escape Velocity', 'year': 1996, 'scale': 2,
           'planets': [2002, 2019, 2013, 2009, 2016, 2000], 'moons': [2034, 2035, 2037, 2039], 'stations': [2028, 2030, 2026],
           'ships': ['shuttlecraft', 'confederate-frigate', 'rapier', 'lightning', 'luxury-liner', 'rebel-cruiser',
                     'kestrel', 'manta', 'corvette', 'alien-fighter', 'alien-cruiser'],
           'fighters': ['rapier', 'lightning', 'manta', 'alien-fighter', 'kestrel'], 'beams': [147, 142, 152]},
    'evo': {'name': 'EV Override', 'year': 2000, 'scale': 2,
            'planets': [2000, 2010, 2014, 2012, 2019, 2003], 'moons': [2028, 2029, 2031, 2033], 'stations': [2026, 2025, 2024],
            'ships': ['ue-fighter', 'ue-destroyer', 'helian', 'voinian-frigate', 'krait', 'turncoat', 'lazira'],
            'fighters': ['ue-fighter', 'krait', 'helian'], 'beams': [146, 155]},
    'evn': {'name': 'EV Nova', 'year': 2002, 'scale': 1,
            'planets': [2005, 2029, 2009, 2007, 2017, 2002, 2028], 'moons': [2003, 2061, 2060, 2015], 'stations': [2036, 2037, 2046, 2035],
            'ships': ['shuttle', 'pegasus', 'starbridge', 'starliner', 'lightning', 'valkyrie', 'argosy', 'firebird',
                      'phoenix', 'thunderhead', 'manta', 'viper', 'wraith', 'vellos-arrow', 'zephyr', 'scarab', 'dragon'],
            'fighters': ['viper', 'lightning', 'firebird', 'vellos-arrow', 'zephyr'], 'beams': [146, 142, 166]},
}
BEAM_AT = (48, 50, 54)   # wëap: beam length, beam width, beam colour (0x00RRGGBB)


def write_era(g, res, ship_sizes):
    """One game's banner art: its stills as era/<game>-<rlëD ID>.png, and what eras.json says of it."""
    e = ERAS[g]
    os.makedirs(os.path.join(OUT, 'era'), exist_ok=True)
    out = {k: e[k] for k in ('name', 'year', 'scale', 'fighters')}
    for kind in ('planets', 'moons', 'stations'):
        out[kind] = []
        for rid in e[kind]:
            if ('rlëD', rid) not in res:
                continue
            w, h, frames = decode(res[('rlëD', rid)])
            name = 'era/%s-%d.png' % (g, rid)
            write_png(os.path.join(OUT, name), w, h, frames[0])
            out[kind].append({'file': name, 'w': w, 'h': h})
    pre = '' if g == 'evn' else g + '-'
    out['ships'] = [{'ship': pre + n, 'size': ship_sizes[pre + n][0], 'frames': ship_sizes[pre + n][1]}
                    for n in e['ships'] if pre + n in ship_sizes]
    out['fighters'] = [pre + n for n in e['fighters'] if pre + n in ship_sizes]
    out['beams'] = []
    for wid in e['beams']:
        d = res.get(('wëap', wid))
        if not d:
            continue
        length, width = struct.unpack_from('>hh', d, BEAM_AT[0])
        colour = struct.unpack_from('>I', d, BEAM_AT[2])[0] & 0xffffff
        if length > 0:
            out['beams'].append({'length': length, 'width': max(1, width), 'color': '#%06x' % colour})
    return out


STILLS = {
    'planet-a': 2005, 'planet-b': 2025, 'planet-c': 2062, 'planet-d': 2064, 'planet-e': 2000,
    'planet-f': 2013, 'planet-g': 2007, 'planet-h': 2012, 'planet-i': 2004, 'planet-j': 2050,
    'station-a': 2039, 'station-b': 2018, 'station-c': 2020, 'station-d': 2049,
}


def rgba(v):
    r, g, b = (v >> 10) & 31, (v >> 5) & 31, v & 31
    return bytes(((r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2), 255))


def decode(data):
    """rlëD: a 16-byte header, then per frame a stream of 4-byte tokens (opcode in the top byte,
    a byte count in the low 24 bits): 0 end of frame, 1 next line, 2 pixels (xRGB 1555, padded to
    4 bytes), 3 transparent run, 4 run of one colour."""
    w, h, depth, _palette, frames = struct.unpack_from('>hhhhh', data, 0)
    if depth != 16:
        raise ValueError('not a 16-bit sprite')
    p, out = 16, []
    for _ in range(frames):
        px = bytearray(w * h * 4)
        x, y = 0, -1
        while True:
            tok = struct.unpack_from('>I', data, p)[0]
            p += 4
            op, n = tok >> 24, tok & 0xffffff
            if op == 0:
                break
            if op == 1:
                x, y = 0, y + 1
            elif op == 2:
                for i in range(n // 2):
                    o = (y * w + x) * 4
                    px[o:o + 4] = rgba(struct.unpack_from('>H', data, p + 2 * i)[0])
                    x += 1
                p += n + (-n & 3)
            elif op == 3:
                x += n // 2
            elif op == 4:
                c = rgba(struct.unpack_from('>H', data, p)[0])
                p += 4
                for _ in range(n // 2):
                    o = (y * w + x) * 4
                    px[o:o + 4] = c
                    x += 1
            else:
                raise ValueError('unknown opcode %d' % op)
        out.append(px)
    return w, h, out


def unpackbits(src, n, unit=1):
    out, i = bytearray(), 0
    while len(out) < n * unit and i < len(src):
        c = src[i]
        i += 1
        if c < 128:
            out += src[i:i + (c + 1) * unit]
            i += (c + 1) * unit
        elif c > 128:
            out += src[i:i + unit] * (257 - c)
            i += unit
    return out[:n * unit]


def region_mask(rgn, left, top, w, h):
    """A QuickDraw region as one flag per pixel of a w x h box at (left, top). A region past its
    10-byte header is inversion lines: y, then x pairs that flip [x1, x2), ending in 0x7FFF. A row is
    inside where an odd number of lines at or above it flip it."""
    size, rt, rl, rb, rr = struct.unpack_from('>Hhhhh', rgn, 0)
    mask = bytearray(w * h)
    if size <= 10:  # a plain rectangle
        for y in range(max(rt, top), min(rb, top + h)):
            for x in range(max(rl, left), min(rr, left + w)):
                mask[(y - top) * w + x - left] = 1
        return mask
    row, q, flips = bytearray(w), 10, {}
    while q + 2 <= len(rgn):
        y = struct.unpack_from('>h', rgn, q)[0]
        q += 2
        if y == 0x7FFF:
            break
        xs = []
        while True:
            x = struct.unpack_from('>h', rgn, q)[0]
            q += 2
            if x == 0x7FFF:
                break
            xs.append(x)
        flips[y] = xs
    for y in range(top, top + h):
        xs = flips.get(y, [])
        for a, b in zip(xs[0::2], xs[1::2]):
            for x in range(max(a, left), min(b, left + w)):
                row[x - left] ^= 1
        mask[(y - top) * w:(y - top + 1) * w] = row
    return mask


def decode_pict(d):
    """A PICT 2 picture of one pixel map, as the TCs' interface pictures and plug-ins' shipyard
    pictures are: DirectBits at 16 or 32 bits, or PackBits with a colour table, each with or without
    a mask region (outside it the picture is transparent, as the game draws it). Returns width,
    height and RGBA bytes."""
    p, px, w = 10, None, 0
    while p < len(d):
        p += p & 1
        op = struct.unpack_from('>H', d, p)[0]
        p += 2
        if op == 0x0011:
            p += 2
        elif op == 0x0C00:
            p += 24
        elif op in (0x0000, 0x001E):
            pass
        elif op == 0x0001:
            p += struct.unpack_from('>H', d, p)[0]
        elif op == 0x00A0:
            p += 2
        elif op == 0x00A1:
            p += 4 + struct.unpack_from('>H', d, p + 2)[0]
        elif op == 0x00FF:
            break
        elif op in (0x0098, 0x0099, 0x009A, 0x009B):
            direct = op in (0x009A, 0x009B)
            p += 4 if direct else 0
            rb, top, left, bottom, right = struct.unpack_from('>Hhhhh', d, p)
            rb &= 0x3fff
            packtype, size, comps = struct.unpack_from('>H', d, p + 12)[0], *struct.unpack_from('>hh', d, p + 28)
            p += 10 + 36
            pal = {}
            if not direct:
                _, flags, n = struct.unpack_from('>IHH', d, p)
                p += 8
                for k in range(n + 1):
                    v, r, g, b = struct.unpack_from('>HHHH', d, p)
                    p += 8
                    pal[k if flags & 0x8000 else v] = bytes((r >> 8, g >> 8, b >> 8, 255))
            p += 18  # source and destination rectangles, transfer mode
            mask = None
            if op in (0x0099, 0x009B):
                rlen = struct.unpack_from('>H', d, p)[0]
                mask = region_mask(d[p:p + rlen], left, top, right - left, bottom - top)
                p += rlen
            rw, rh = right - left, bottom - top
            if px is None:
                w, h, px = rw, rh, bytearray(rw * rh * 4)
            for y in range(rh):
                if rb < 8:
                    row = d[p:p + rb]
                    p += rb
                else:
                    cnt = struct.unpack_from('>H', d, p)[0] if rb > 250 else d[p]
                    p += 2 if rb > 250 else 1
                    data = d[p:p + cnt]
                    p += cnt
                    row = (unpackbits(data, rw, 2) if direct and size == 16 else
                           unpackbits(data, rw * comps) if direct and packtype == 4 else unpackbits(data, rb))
                for x in range(min(rw, w)):
                    if direct and size == 32:
                        o = (comps - 3) * rw + x
                        c = bytes((row[o], row[o + rw], row[o + 2 * rw], 255))
                    elif direct:
                        c = rgba(struct.unpack_from('>H', row, 2 * x)[0])
                    else:
                        bit = x * size
                        c = pal.get((row[bit >> 3] >> (8 - size - (bit & 7))) & ((1 << size) - 1), b'\0\0\0\xff')
                    o = (y * w + x) * 4
                    px[o:o + 4] = c if mask is None or mask[y * rw + x] else b'\0\0\0\0'
        else:
            raise ValueError('PICT opcode %04x' % op)
    return w, len(px) // (4 * w), px


def write_png(path, w, h, px):
    raw = b''.join(b'\0' + bytes(px[y * w * 4:(y + 1) * w * 4]) for y in range(h))

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def shrink(w, h, px, k):
    """Average each k x k block, for a picture k times smaller."""
    nw, nh = w // k, h // k
    out = bytearray(nw * nh * 4)
    for y in range(nh):
        for x in range(nw):
            acc = [0, 0, 0, 0]
            for yy in range(y * k, y * k + k):
                for xx in range(x * k, x * k + k):
                    o = (yy * w + xx) * 4
                    for c in range(4):
                        acc[c] += px[o + c]
            out[(y * nw + x) * 4:(y * nw + x) * 4 + 4] = bytes(v // (k * k) for v in acc)
    return nw, nh, out


def trim(w, h, px):
    """Cut a sprite down to its visible pixels."""
    rows = [y for y in range(h) if any(px[(y * w + x) * 4 + 3] for x in range(w))]
    cols = [x for x in range(w) if any(px[(y * w + x) * 4 + 3] for y in range(h))]
    if not rows:
        return w, h, px
    x0, x1, y0, y1 = cols[0], cols[-1] + 1, rows[0], rows[-1] + 1
    out = bytearray()
    for y in range(y0, y1):
        out += px[(y * w + x0) * 4:(y * w + x1) * 4]
    return x1 - x0, y1 - y0, out


def stand_in(pid, pattern, code, rid, frame, of, tmp):
    found = glob.glob(os.path.join(CONVERTED, 'Plugins', pattern))
    if not found:
        return None
    res = {}
    with zipfile.ZipFile(found[0]) as z:
        for n in z.namelist():
            if n.lower().endswith('.rez'):
                for c, i, b in read_rez(z.read(n)):
                    res.setdefault((c, i), b)
    if code == 'PICT':
        w, h, px = decode_pict(res[(code, rid)])
    else:
        w, h, frames = decode(res[(code, rid)])
        w, h, px = trim(w, h, frames[frame]) if of == 'ship' else (w, h, frames[frame])
    k = -(-max(w, h) // PIC_MAX)
    if k > 1:
        w, h, px = shrink(w, h, px, k)
    write_png(tmp, w, h, px)
    return {'file': pid + '.png', 'width': w, 'height': h, 'of': of, 'from': '%s %d' % (code, rid), 'stand_in': True}


def write_pictures():
    """The site's own copy of each sample item's picture, named as the real site names them:
    pics/<id>-<first 12 hex digits of its SHA-256>.png. pics/pictures.js holds {id: picture}, the
    `picture` objects from index.json, for the mockup pages to read."""
    pics = os.path.join(OUT, 'pics')
    shutil.rmtree(pics, ignore_errors=True)
    os.makedirs(pics)
    with open(os.path.join(HERE, 'mockup', 'archive.html'), encoding='utf-8') as f:
        ids = set(re.findall(r"\{ id: (\d+)", f.read()))
    chosen = {}
    index = os.path.join(CONVERTED, 'index.json')
    if os.path.isfile(index):
        with open(index, encoding='utf-8') as f:
            items = json.load(f)
        for it in items['items'] if isinstance(items, dict) else items:
            p = it.get('picture')
            src = p and os.path.join(CONVERTED, 'pictures', p['file'])
            if p and it['id'] in ids and os.path.isfile(src):
                chosen[it['id']] = (src, dict(p))
    for pid, args in SAMPLE_PICS.items():
        if pid not in chosen:
            tmp = os.path.join(pics, 'stand-in-%s.png' % pid)
            p = stand_in(pid, *args, tmp)
            if p:
                chosen[pid] = (tmp, p)
    for pid, (src, p) in sorted(chosen.items()):
        with open(src, 'rb') as f:
            data = f.read()
        p['sha256'], p['size'] = hashlib.sha256(data).hexdigest(), len(data)
        with open(os.path.join(pics, '%s-%s.png' % (pid, p['sha256'][:12])), 'wb') as f:
            f.write(data)
        if os.path.basename(src).startswith('stand-in-'):
            os.remove(src)
    with open(os.path.join(pics, 'pictures.js'), 'w', encoding='utf-8') as f:
        f.write('// made by extract_art.py: each sample item\'s `picture`, as in index.json\nwindow.PICTURES = %s;\n'
                % json.dumps({k: v[1] for k, v in sorted(chosen.items())}, indent=1))
    print('plug-in pictures: %s' % (', '.join('%s %dx%d%s' % (k, v[1]['width'], v[1]['height'],
          ' (stand-in)' if v[1].get('stand_in') else '') for k, v in sorted(chosen.items())) or 'none'))


def strip(frames, w, h, pick):
    n = len(pick)
    out = bytearray(w * n * h * 4)
    for k, fi in enumerate(pick):
        for y in range(h):
            dst = (y * w * n + k * w) * 4
            out[dst:dst + w * 4] = frames[fi][y * w * 4:(y + 1) * w * 4]
    return out


def write_ship(res, sid, name):
    """One ship's rotation frames as a strip: its shän gives the sprite and the frames per turn."""
    shan = res[('shän', sid)]
    base = struct.unpack_from('>h', shan, 0)[0]
    per_turn = struct.unpack_from('>h', shan, 52)[0] or 36
    w, h, frames = decode(res[('rlëD', base)])
    write_png(os.path.join(OUT, name), w * per_turn, h, strip(frames, w, h, range(per_turn)))
    return w, per_turn


def main():
    res = {}
    files = sorted(glob.glob(os.path.join(GAME, 'Nova Files', '*.rez')))
    if not files:
        sys.exit('No .rez files in %r. Pass your EV Nova folder.' % os.path.join(GAME, 'Nova Files'))
    for f in files:
        with open(f, 'rb') as fh:
            for code, rid, b in read_rez(fh.read()):
                res[(code, rid)] = b
    os.makedirs(OUT, exist_ok=True)
    sizes, eras = {}, {}
    for name, sid in SHIPS.items():
        sizes[name] = write_ship(res, sid, 'ship-%s.png' % name)
    for name, rid in STILLS.items():
        w, h, frames = decode(res[('rlëD', rid)])
        write_png(os.path.join(OUT, name + '.png'), w, h, frames[0])
    print('%d ships and %d stills in %s' % (len(SHIPS), len(STILLS), OUT))
    eras['evn'] = write_era('evn', res, sizes)
    for game, folder in TCS.items():
        files = sorted(glob.glob(os.path.join(folder, 'Nova Files', '*.rez')))
        if not files:
            print('No %s total conversion in %r: its tab keeps the plain look' % (game, folder))
            continue
        tc = {}
        for f in files:
            with open(f, 'rb') as fh:
                for code, rid, b in read_rez(fh.read()):
                    tc[(code, rid)] = b
        w, h, px = decode_pict(tc[('PICT', SCENE)])
        write_png(os.path.join(OUT, 'scene-%s.png' % game), w, h, px)
        for name, sid in TC_SHIPS[game].items():
            sizes['%s-%s' % (game, name)] = write_ship(tc, sid, 'ship-%s-%s.png' % (game, name))
        eras[game] = write_era(game, tc, sizes)
        font = os.path.join(folder, 'Sillycon.ttf')
        if os.path.isfile(font):
            shutil.copy2(font, os.path.join(OUT, 'Sillycon.ttf'))
        print('%s: %d ships, scene-%s.png%s' % (game, len(TC_SHIPS[game]), game,
                                               ', Sillycon.ttf' if os.path.isfile(font) else ''))
    with open(os.path.join(OUT, 'era', 'eras.json'), 'w', encoding='utf-8') as f:
        json.dump(eras, f, indent=1)
    print('banner: %s' % ', '.join('%s (%d planets, %d ships, %d beams)' % (g, len(e['planets']), len(e['ships']), len(e['beams']))
                                   for g, e in eras.items()))
    write_pictures()


if __name__ == '__main__':
    main()
