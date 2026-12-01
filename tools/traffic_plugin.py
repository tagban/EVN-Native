#!/usr/bin/env python3
"""A test plug-in that fills one system with one kind of ship, made from the game's own files (no
game data in git), in an edition folder under generated/ as the player's ~/EV Nova would be.

    python3 tools/traffic_plugin.py [--ship Leviathan] [--system Kania] [--count 4] [--ai 1]
        [--govt -1 | --derelict] [--start-ship "Fed Patrol Boat"] [--start-speed 120] [--inertialess] [--still]
        [--empty | --stellars Earth,Mars]
        [--home generated/home-combat]
        [--edition "EV Nova"]
        [--game "generated/run/EV Nova"] [--data "<a TC>/Nova Files"]

"Traffic Test.rez" holds:
- a new düde (600): that ship only, with the AI type (1 wimpy trader, 2 brave trader, 3 warship,
  4 interceptor) and government given (-1 independent); the player can hit it;
- with --derelict, a new gövt with "Ships start disabled (derelicts)" for those ships instead, so
  they can be boarded without a fight;
- the system's sÿst with every traffic slot on that düde (100%), no named characters (përs), no
  asteroids or interference, and the given average ship count;
- with --still, that shïp with no acceleration, speed or turning: a target that sits where it
  appears (every ship of that type, for as long as the plug-in is on); --crew sets its crew (fewer
  makes it easier to capture);
- with --empty, the system without its planets and stations, so no defence fleet joins a fight
  (attacking a ship near a station brings its defenders, who fire at the player); with --stellars,
  only the planets and stations named (IDs or names, commas between);
- every chär with all its starting systems set to that system, so a new pilot starts there, and
  with --start-ship, in that ship (to fight with more than the Shuttle's one Light Blaster);
  --start-speed caps its top speed, and --inertialess makes it stop when the thrust stops (the
  shïp flag), so a script can stop by a target and board it.

--ship, --start-ship and --system take an ID or a name (the first match, ignoring case). The system defaults to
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
    ap.add_argument('--derelict', action='store_true', help='the ships start disabled, to board')
    ap.add_argument('--dude-id', type=int, default=600)
    ap.add_argument('--start-ship', help="the new pilot's ship (default: the chär's own)")
    ap.add_argument('--start-speed', type=int, help="the new pilot's ship's top speed (300 = average)")
    ap.add_argument('--inertialess', action='store_true', help="the new pilot's ship stops when it stops thrusting")
    ap.add_argument('--still', action='store_true', help='the ship can\'t move or turn')
    ap.add_argument('--crew', type=int, help="the ship's crew (fewer makes it easier to capture; 0 can't be boarded)")
    ap.add_argument('--empty', action='store_true', help='no planets or stations in the system')
    ap.add_argument('--stellars', help='keep only these planets and stations (IDs or names, commas between)')
    a = ap.parse_args()

    res = load(a.data or os.path.join(a.game, 'Nova Files'))
    ships, systs, chars = res.get('shïp', {}), res.get('sÿst', {}), res.get('chär', {})
    if not ships or not systs or not chars:
        raise SystemExit('no shïp, sÿst or chär resources found')
    ship = pick(ships, a.ship, 'shïp')
    start = pick(ships, a.start_ship, 'shïp') if a.start_ship else None
    if a.dude_id in res.get('düde', {}):
        raise SystemExit('düde %d is taken; pick another with --dude-id' % a.dude_id)
    if a.system:
        syst = pick(systs, a.system, 'sÿst')
    else:
        default = [rid for rid in sorted(chars) if struct.unpack_from('>H', chars[rid][1], 306)[0] & 1]
        first = chars[(default or sorted(chars))[0]][1]
        syst = next(s for s in struct.unpack_from('>4h', first, 6) if s >= 128)

    out, govt = [], a.govt
    if a.derelict:
        govts = res.get('gövt', {})
        if not govts:
            raise SystemExit('no gövt resources found')
        govt = max(govts) + 1
        g = bytearray(govts[min(govts)][1])               # the first one's layout, then cleared
        struct.pack_into('>hHH', g, 0, -1, 0x0800, 0)     # no voice; Ships start disabled (derelicts)
        struct.pack_into('>5h', g, 10, 0, 0, 0, 0, 0)     # no penalties (smuggle .. shoot)
        struct.pack_into('>12h', g, 24, *[-1] * 12)       # no classes, allies or enemies
        g[52:84] = b'Derelict'.ljust(32, b'\0')          # comms name, target code
        g[100:164] = b'Derelict'.ljust(64, b'\0')
        out.append(('gövt'.encode('mac_roman'), govt, 'Derelict', bytes(g)))
    dude = struct.pack('>hhHH', a.ai, govt, 0, 0)
    dude += struct.pack('>16h', ship, *[-1] * 15) + struct.pack('>16h', 100, *[0] * 15) + bytes(16)
    assert len(dude) == 88

    s = bytearray(systs[syst][1])
    struct.pack_into('>8h', s, 68, a.dude_id, *[-1] * 7)  # traffic: our düde only
    struct.pack_into('>8h', s, 84, 100, *[0] * 7)
    struct.pack_into('>h', s, 100, a.count)              # average ship count
    struct.pack_into('>hh', s, 106, 0, 0)                # no asteroids, no interference
    struct.pack_into('>8h', s, 110, *[-1] * 8)           # no named characters
    struct.pack_into('>8h', s, 126, *[0] * 8)
    if a.empty or a.stellars is not None:
        spobs = res.get('spöb', {})
        keep = [pick(spobs, k.strip(), 'spöb') for k in (a.stellars or '').split(',') if k.strip()]
        here = [x for x in struct.unpack_from('>16h', s, 36) if x in keep]
        if len(here) != len(keep):
            raise SystemExit('not all of %s are in %s' % (a.stellars, systs[syst][0]))
        struct.pack_into('>16h', s, 36, *(here + [-1] * (16 - len(here))))

    out += [('düde'.encode('mac_roman'), a.dude_id, 'Traffic Test', dude),
            ('sÿst'.encode('mac_roman'), syst, systs[syst][0], bytes(s))]
    if a.still or a.crew is not None:
        sd = bytearray(ships[ship][1])
        if a.still:
            struct.pack_into('>hhh', sd, 4, 0, 0, 0)      # acceleration, top speed, turn rate
        if a.crew is not None:
            struct.pack_into('>h', sd, 68, a.crew)
        out.append(('shïp'.encode('mac_roman'), ship, ships[ship][0], bytes(sd)))
    if a.start_speed is not None or a.inertialess:
        mine = start if start is not None else struct.unpack_from('>h', chars[sorted(chars)[0]][1], 4)[0]
        if mine == ship and (a.still or a.crew is not None):
            raise SystemExit('the starting ship and the target shïp are the same')
        sd = bytearray(ships[mine][1])
        if a.start_speed is not None:
            struct.pack_into('>h', sd, 6, a.start_speed)
        if a.inertialess:
            struct.pack_into('>H', sd, 98, struct.unpack_from('>H', sd, 98)[0] | 0x0040)
        out.append(('shïp'.encode('mac_roman'), mine, ships[mine][0], bytes(sd)))
    for rid in sorted(chars):
        c = bytearray(chars[rid][1])
        struct.pack_into('>4h', c, 6, syst, syst, syst, syst)
        if start is not None:
            struct.pack_into('>h', c, 4, start)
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
    print('%s: %d x %s (shïp %d, AI %d, gövt %d) in %s (sÿst %d); %d chär start there%s'
          % (os.path.join(plugins, NAME), a.count, ships[ship][0], ship, a.ai, govt,
             systs[syst][0], syst, len(chars), ' in a %s' % ships[start][0] if start is not None else ''))


if __name__ == '__main__':
    main()
