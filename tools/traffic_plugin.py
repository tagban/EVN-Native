#!/usr/bin/env python3
"""A test plug-in that fills one system with one kind of ship, made from the game's own files (no
game data in git), in an edition folder under generated/ as the player's ~/EV Nova would be.

    python3 tools/traffic_plugin.py [--ship Leviathan] [--system Kania] [--count 4] [--ai 1]
        [--govt -1] [--home generated/home-combat] [--edition "EV Nova"]
        [--game "generated/run/EV Nova"] [--data "<a TC>/Nova Files"]

"Traffic Test.rez" holds:
- a new düde (600): that ship only, with the AI type (1 wimpy trader, 2 brave trader, 3 warship,
  4 interceptor) and government given (-1 independent); the player can hit it;
- the system's sÿst with every traffic slot on that düde (100%), no named characters (përs), no
  asteroids or interference, and the given average ship count;
- every chär with all its starting systems set to that system, so a new pilot starts there.

--ship and --system take an ID or a name (the first match, ignoring case). The system defaults to
the default chär's first starting system. The edition's Pilots is emptied and its edition.json
chooses the plug-in, so a run starts with no pilot and only this plug-in.
"""
import argparse
import json
import os
import shutil
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_plugins import write_rez  # noqa: E402

NAME = 'Traffic Test.rez'


def read_rez_named(data):
    """(type, id, name, data) for each resource of a Windows .rez ("BRGR") file."""
    assert data[:4] == b'BRGR'
    _, base, n = struct.unpack_from('<III', data, 12)
    entries = [struct.unpack_from('<III', data, 24 + 12 * i) for i in range(n)]
    mo = entries[-1][0]
    tl, ntypes = struct.unpack_from('>II', data, mo)
    for t in range(ntypes):
        code, rl, cnt = struct.unpack_from('>4sII', data, mo + tl + 12 * t)
        for r in range(cnt):
            at = mo + rl + 266 * r
            idx, _, rid = struct.unpack_from('>I4sh', data, at)
            name = data[at + 10:at + 266].split(b'\0')[0].decode('mac_roman')
            off, size, _ = entries[idx - base]
            yield code.decode('mac_roman'), rid, name, data[off:off + size]


def load(folder):
    """{type: {id: (name, data)}}; a later file overrides an earlier one, as the game loads them."""
    res = {}
    for f in sorted(os.listdir(folder)):
        if f.lower().endswith('.rez'):
            with open(os.path.join(folder, f), 'rb') as fh:
                for code, rid, name, data in read_rez_named(fh.read()):
                    res.setdefault(code, {})[rid] = (name, data)
    return res


def pick(table, key, what):
    if key.lstrip('-').isdigit():
        rid = int(key)
        if rid not in table:
            raise SystemExit('no %s %d' % (what, rid))
        return rid
    for rid in sorted(table):
        if table[rid][0].lower() == key.lower():
            return rid
    raise SystemExit('no %s named %r' % (what, key))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--game', default='generated/run/EV Nova')
    ap.add_argument('--data', help="the data folder (default: the game's Nova Files)")
    ap.add_argument('--home', default='generated/home-combat')
    ap.add_argument('--edition', default='EV Nova')
    ap.add_argument('--ship', default='Leviathan')
    ap.add_argument('--system')
    ap.add_argument('--count', type=int, default=4)
    ap.add_argument('--ai', type=int, default=1, choices=(1, 2, 3, 4))
    ap.add_argument('--govt', type=int, default=-1)
    ap.add_argument('--dude-id', type=int, default=600)
    a = ap.parse_args()

    res = load(a.data or os.path.join(a.game, 'Nova Files'))
    ships, systs, chars = res.get('shïp', {}), res.get('sÿst', {}), res.get('chär', {})
    if not ships or not systs or not chars:
        raise SystemExit('no shïp, sÿst or chär resources found')
    ship = pick(ships, a.ship, 'shïp')
    if a.dude_id in res.get('düde', {}):
        raise SystemExit('düde %d is taken; pick another with --dude-id' % a.dude_id)
    if a.system:
        syst = pick(systs, a.system, 'sÿst')
    else:
        default = [rid for rid in sorted(chars) if struct.unpack_from('>H', chars[rid][1], 306)[0] & 1]
        first = chars[(default or sorted(chars))[0]][1]
        syst = next(s for s in struct.unpack_from('>4h', first, 6) if s >= 128)

    dude = struct.pack('>hhHH', a.ai, a.govt, 0, 0)
    dude += struct.pack('>16h', ship, *[-1] * 15) + struct.pack('>16h', 100, *[0] * 15) + bytes(16)
    assert len(dude) == 88

    s = bytearray(systs[syst][1])
    struct.pack_into('>8h', s, 68, a.dude_id, *[-1] * 7)  # traffic: our düde only
    struct.pack_into('>8h', s, 84, 100, *[0] * 7)
    struct.pack_into('>h', s, 100, a.count)              # average ship count
    struct.pack_into('>hh', s, 106, 0, 0)                # no asteroids, no interference
    struct.pack_into('>8h', s, 110, *[-1] * 8)           # no named characters
    struct.pack_into('>8h', s, 126, *[0] * 8)

    out = [('düde'.encode('mac_roman'), a.dude_id, 'Traffic Test', dude),
           ('sÿst'.encode('mac_roman'), syst, systs[syst][0], bytes(s))]
    for rid in sorted(chars):
        c = bytearray(chars[rid][1])
        struct.pack_into('>4h', c, 6, syst, syst, syst, syst)
        out.append(('chär'.encode('mac_roman'), rid, chars[rid][0], bytes(c)))

    ed = os.path.join(a.home, a.edition)
    plugins = os.path.join(ed, 'Plugins')
    shutil.rmtree(plugins, ignore_errors=True)
    os.makedirs(plugins)
    write_rez(os.path.join(plugins, NAME), out)
    shutil.rmtree(os.path.join(ed, 'Pilots'), ignore_errors=True)
    os.makedirs(os.path.join(ed, 'Pilots'))
    with open(os.path.join(ed, 'edition.json'), 'w') as f:
        json.dump({'plugins': [NAME]}, f)
    print('%s: %d x %s (shïp %d, AI %d, gövt %d) in %s (sÿst %d); %d chär start there'
          % (os.path.join(plugins, NAME), a.count, ships[ship][0], ship, a.ai, a.govt,
             systs[syst][0], syst, len(chars)))


if __name__ == '__main__':
    main()
