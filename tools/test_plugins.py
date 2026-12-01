#!/usr/bin/env python3
"""Two small plug-ins for the shell's plug-in test, made from the game's own files (no game data in
git): an edition folder under generated/home, as the player's ~/EV Nova would be.

  python3 tools/test_plugins.py [--game "generated/run/EV Nova"] [--home generated/home]

- "Orange Menu.rez": the game's cölr 128 with the menu's two reds turned orange. Loaded, the main
  menu's text (the game's and the shell's plug-ins line) turns orange.
- "Quiet Test.rez": one STR# nobody reads (id 31999).

The edition's Pilots and edition.json are emptied, so a run starts with no pilot and no plug-ins.
"""
import argparse
import os
import shutil
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from nova_types import read_rez  # noqa: E402


def write_rez(path, resources):
    """resources: [(type as Mac Roman bytes, id, name, data)]. Nova's Windows .rez ("BRGR"):
    little-endian entries (the last one the map), "resource.map", the data, then the big-endian map."""
    n = len(resources) + 1
    head = 24 + 12 * n
    name = b'resource.map\0'
    off = head + len(name)
    entries, blobs = [], []
    for _, _, _, data in resources:
        entries.append((off, len(data), 0))
        blobs.append(data)
        off += len(data)
    types = []
    for t, rid, nm, _ in resources:
        if t not in types:
            types.append(t)
    refs = []
    for t in types:
        for i, (rt, rid, nm, _) in enumerate(resources):
            if rt == t:
                refs.append((i + 1, t, rid, nm))
    tl = 8
    rl0 = tl + 12 * len(types)
    m = struct.pack('>II', tl, len(types))
    at = rl0
    for t in types:
        cnt = sum(1 for r in refs if r[1] == t)
        m += struct.pack('>4sII', t, at, cnt)
        at += 266 * cnt
    for idx, t, rid, nm in refs:
        m += struct.pack('>I4sh', idx, t, rid) + nm.encode('mac_roman')[:255].ljust(256, b'\0')
    entries.append((off, len(m), 24 + 12 * (n - 1)))
    out = b'BRGR' + struct.pack('<IIIII', 1, head + 1, 1, 1, n)
    out += b''.join(struct.pack('<III', *e) for e in entries) + name + b''.join(blobs) + m
    with open(path, 'wb') as f:
        f.write(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--game', default='generated/run/EV Nova')
    ap.add_argument('--home', default='generated/home')
    a = ap.parse_args()
    colr = None
    files = sorted(os.listdir(os.path.join(a.game, 'Nova Files')))
    for f in files:
        if f.endswith('.rez'):
            with open(os.path.join(a.game, 'Nova Files', f), 'rb') as fh:
                for code, rid, data in read_rez(fh.read()):
                    if code == 'cölr' and rid == 128:
                        colr = bytearray(data)
    if colr is None:
        raise SystemExit('no cölr 128 in %s/Nova Files' % a.game)
    struct.pack_into('>II', colr, 78, 0x00FF9A00, 0x00A05A00)  # MenuColor1, MenuColor2
    ed = os.path.join(a.home, 'EV Nova')
    plugins = os.path.join(ed, 'Plugins')
    os.makedirs(plugins, exist_ok=True)
    write_rez(os.path.join(plugins, 'Orange Menu.rez'), [('cölr'.encode('mac_roman'), 128, 'Orange', bytes(colr))])
    strs = struct.pack('>h', 1) + bytes([5]) + b'quiet'
    write_rez(os.path.join(plugins, 'Quiet Test.rez'), [(b'STR#', 31999, 'Quiet', strs)])
    shutil.rmtree(os.path.join(ed, 'Pilots'), ignore_errors=True)
    os.makedirs(os.path.join(ed, 'Pilots'))
    if os.path.exists(os.path.join(ed, 'edition.json')):
        os.remove(os.path.join(ed, 'edition.json'))
    for f in sorted(os.listdir(plugins)):
        print(os.path.join(plugins, f))


if __name__ == '__main__':
    main()
