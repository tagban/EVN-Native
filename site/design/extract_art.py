#!/usr/bin/env python3
"""Extract the sprites the evedit.net mockups use, from your own copy of EV Nova.

Reads the 16-bit sprites (rlëD) in EV Nova's `Nova Files` and writes PNGs to generated/site-art/,
which git ignores: the game's art never enters the repository. Ships are written as one strip of
rotation frames (frame 0 points north, then clockwise); planets and stations as single frames.

    python3 site/design/extract_art.py ["<EV Nova folder>"]

The real site's build will do the same from CE's download, into one folder that can be swapped out.
"""
import glob
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
from nova_types import read_rez  # noqa: E402  (the .rez reader the type tables already use)

GAME = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'inputs', 'ce-full', 'extracted', 'EV Nova')
OUT = os.path.join(ROOT, 'generated', 'site-art')

# name: shïp ID (its shän gives the sprite and the frames per turn)
SHIPS = {
    'shuttle': 128, 'leviathan': 131, 'pegasus': 132, 'starbridge': 133, 'starliner': 134, 'lightning': 135,
    'valkyrie': 137, 'argosy': 138, 'fed-carrier': 143, 'manticore': 146, 'aurora-cruiser': 154,
    'firebird': 155, 'phoenix': 156, 'thunderhead': 157, 'arachnid': 158, 'dragon': 159, 'cambrian': 160,
    'manta': 161, 'scarab': 162, 'raven': 164, 'viper': 167, 'wraith': 168, 'vellos-arrow': 174,
    'krypt-pod': 176, 'zephyr': 186,
}
# name: rlëD ID, single frame (stellar objects are spïn 1000+n, rlëD 2000+n)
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


def write_png(path, w, h, px):
    raw = b''.join(b'\0' + bytes(px[y * w * 4:(y + 1) * w * 4]) for y in range(h))

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def strip(frames, w, h, pick):
    n = len(pick)
    out = bytearray(w * n * h * 4)
    for k, fi in enumerate(pick):
        for y in range(h):
            dst = (y * w * n + k * w) * 4
            out[dst:dst + w * 4] = frames[fi][y * w * 4:(y + 1) * w * 4]
    return out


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
    for name, sid in SHIPS.items():
        shan = res[('shän', sid)]
        base = struct.unpack_from('>h', shan, 0)[0]
        per_turn = struct.unpack_from('>h', shan, 52)[0] or 36
        w, h, frames = decode(res[('rlëD', base)])
        write_png(os.path.join(OUT, 'ship-%s.png' % name), w * per_turn, h, strip(frames, w, h, range(per_turn)))
    for name, rid in STILLS.items():
        w, h, frames = decode(res[('rlëD', rid)])
        write_png(os.path.join(OUT, name + '.png'), w, h, frames[0])
    print('%d ships and %d stills in %s' % (len(SHIPS), len(STILLS), OUT))


if __name__ == '__main__':
    main()
