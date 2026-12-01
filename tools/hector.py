#!/usr/bin/env python3
"""Captain Hector, retired: builds the small plug-in that brings her back to thank the people who made the game.

    python3 tools/hector.py --game "<EV Nova folder>" [--edition nova|ev|evo] [--out <file.rez>] [--ship ID]

--edition picks the thank-yous: nova for EV Nova, ev for Escape Velocity (the EV Classic for Nova TC),
evo for EV Override (EV Override for Nova); --game is the folder the game runs from, with that
edition's Nova Files. tests/hector-visit.txt (EV Nova) and tests/hector-visit-ev.txt (EV and EVO)
check her in a scripted run.

It reads the edition's data the way the game will load it (Nova Files, then Nova Plug-ins, each in name
order) and data/hector.json, and writes one Windows .rez (docs/plugin-format.md section 5) holding:

- one 'përs' per visit in hector.json, all named "Captain Hector", at the highest përs IDs nobody uses
  (below 1150: 1150 is a special slot the engine spawns on its own, and slot 1151 is where the engine
  builds its old Shareware Enforcer). Their LinkSyst is 30000, outside every range the game reads (a
  system, a government, its allies or enemies), so the game's own random pick of a përs never takes
  one: she comes only when the runtime asks for her, however many visits there are;
- STR# 7100 and 7101: the lists the game would have loaded, with her lines appended. CommQuote and
  HailQuote point at them.

Nothing anyone else defined changes: the IDs are unused, and the two lists keep every existing line. A
plug-in or TC that brings its own Captain Hector (a 'përs' of that name) wins: the tool writes nothing
and removes an earlier output. This is the prototype; the runtime will do the same at startup (PLAN.md,
'Captain Hector, retired').

The output is derived from the game's data: keep it out of git (generated/, or the run folder).
"""
import argparse, json, os, struct, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PERS_FIRST, PERS_LAST = 128, 1149  # 1150 (slot 1022) and 1151 (slot 1023) are the engine's
NOWHERE = 30000  # a LinkSyst no range matches: CreatePers (0x4235c0) never picks it at random
OUT_NAME = 'EVN-Native Hector.rez'


def mr(s):
    return s.encode('mac_roman')


def read_rez(data):
    """[(type, id, name, bytes)] from a Windows .rez"""
    if data[:4] != b'BRGR':
        raise ValueError('not a .rez')
    _, base, n = struct.unpack_from('<III', data, 12)
    entries = [struct.unpack_from('<III', data, 24 + 12 * i) for i in range(n)]
    mo = entries[-1][0]
    tl, ntypes = struct.unpack_from('>II', data, mo)
    out = []
    for t in range(ntypes):
        code, rl, cnt = struct.unpack_from('>4sII', data, mo + tl + 12 * t)
        for r in range(cnt):
            at = mo + rl + 266 * r
            idx, _, rid = struct.unpack_from('>I4sh', data, at)
            name = data[at + 10:at + 266].split(b'\0')[0].decode('mac_roman')
            off, size, _ = entries[idx - base]
            out.append((code.decode('mac_roman'), rid, name, data[off:off + size]))
    return out


def write_rez(resources):
    """a Windows .rez from [(type, id, name, bytes)], in the layout CE's own files use"""
    n = len(resources) + 1  # one entry per resource, then the map
    table_end = 24 + 12 * n
    first = table_end + len(b'resource.map\0')
    by_type = {}
    for r in resources:
        by_type.setdefault(r[0], []).append(r)
    # the map: header, type list, then each type's resource list
    types = list(by_type)
    tl = 8
    lists = tl + 12 * len(types)
    m = bytearray(struct.pack('>II', tl, len(types)))
    off = lists
    for t in types:
        m += struct.pack('>4sII', mr(t), off, len(by_type[t]))
        off += 266 * len(by_type[t])
    entry = 1
    order = []
    for t in types:
        for (_, rid, name, data) in by_type[t]:
            nm = mr(name)[:255]
            m += struct.pack('>I4sh', entry, mr(t), rid) + nm + b'\0' * (256 - len(nm))
            order.append(data)
            entry += 1
    out = bytearray()
    entries = []
    pos = first
    for data in order:
        entries.append((pos, len(data), 0))
        pos += len(data)
    entries.append((pos, len(m), table_end - 12))
    out += b'BRGR' + struct.pack('<II', 1, first - 12)
    out += struct.pack('<III', 1, 1, n)
    for e in entries:
        out += struct.pack('<III', *e)
    out += b'resource.map\0'
    for data in order:
        out += data
    out += m
    return bytes(out)


def strs(d):
    n = struct.unpack_from('>H', d, 0)[0]
    p, out = 2, []
    for _ in range(n):
        ln = d[p]
        out.append(d[p + 1:p + 1 + ln])
        p += 1 + ln
    return out


def str_list(items):
    return struct.pack('>H', len(items)) + b''.join(bytes([len(s)]) + s for s in items)


def comm_lines(text, width=30):
    """the lines the hail dialog wraps a comm quote into, about: its box shows four lines of about 32
    characters at 1024 x 768 (seen in tests/hector-visit.txt), so 30 leaves a margin for wider fonts"""
    lines, cur = [], ''
    for word in text.split():
        if cur and len(cur) + 1 + len(word) > width:
            lines.append(cur)
            cur = word
        else:
            cur = (cur + ' ' + word).strip()
    return lines + ([cur] if cur else [])


def load_order(game):
    """the .rez files in the order the game loads them: Nova Files, then Nova Plug-ins (or Plug-ins)"""
    files = []
    for sub in ('Nova Files', 'Nova Plug-ins' if os.path.isdir(os.path.join(game, 'Nova Plug-ins')) else 'Plug-ins'):
        d = os.path.join(game, sub)
        if not os.path.isdir(d):
            continue
        for f in sorted(os.listdir(d), key=str.lower):
            if f.lower().endswith('.rez') and f != OUT_NAME:
                files.append(os.path.join(d, f))
    return files


def pers(f):
    """a 400-byte 'përs' (field table: docs/plugin-types-nova.md)"""
    b = bytearray(400)
    struct.pack_into('>hhhhhh', b, 0, NOWHERE, -1, 1, 1, 0, f['ship'])  # no system, independent, wimpy trader
    struct.pack_into('>12h', b, 12, *([-1] * 12))                   # no extra weapons, counts or ammo
    struct.pack_into('>i', b, 36, 0)                                # no credits
    struct.pack_into('>hhhhhH', b, 40, -1, -1, f['comm'], f['hail'], -1, 0)  # invincible; quotes; no mission
    struct.pack_into('>hhh', b, 308, -1, 0, 0)                      # grants nothing
    sub = mr(f['subtitle'])[:63]
    b[314:314 + len(sub)] = sub
    return bytes(b)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--game', required=True, help='the edition\'s folder (holding Nova Files)')
    ap.add_argument('--edition', default='nova')
    ap.add_argument('--data', default=os.path.join(ROOT, 'data', 'hector.json'))
    ap.add_argument('--out', help='default: <game>/Nova Plug-ins/' + OUT_NAME)
    ap.add_argument('--ship', type=int, help='the ship ID, overriding hector.json')
    a = ap.parse_args()

    cfg = json.load(open(a.data, encoding='utf-8'))
    ed = cfg['editions'][a.edition]
    out = a.out or os.path.join(a.game, 'Nova Plug-ins', OUT_NAME)
    if not ed.get('visits'):
        raise SystemExit('%s: no visits in %s (%s)' % (a.edition, a.data, ed.get('status', 'empty')))
    ship = a.ship if a.ship is not None else ed.get('ship')
    if ship is None:
        raise SystemExit('%s: no ship in %s; pass --ship' % (a.edition, a.data))

    # what the game will have loaded: the last definition of each (type, id) wins
    final, used_pers, hectors = {}, set(), []
    for path in load_order(a.game):
        for t, rid, name, data in read_rez(open(path, 'rb').read()):
            final[(t, rid)] = data
            if t == 'përs':
                used_pers.add(rid)
                if name.strip().lower() == cfg['name'].lower():
                    hectors.append('%s përs %d' % (os.path.basename(path), rid))
    if hectors:
        if os.path.exists(out):
            os.remove(out)
        print('a plug-in or TC brings its own %s (%s): leaving her to it' % (cfg['name'], ', '.join(hectors)))
        return
    if ('shïp', ship) not in final:
        raise SystemExit('ship %d is not in this edition\'s data' % ship)

    visits = ed['visits']
    free = [i for i in range(PERS_LAST, PERS_FIRST - 1, -1) if i not in used_pers][:len(visits)]
    if len(free) < len(visits):
        raise SystemExit('only %d free përs IDs' % len(free))
    comm = strs(final.get(('STR#', 7100), struct.pack('>H', 0)))
    hail = strs(final.get(('STR#', 7101), struct.pack('>H', 0)))
    res = []
    for rid, v in zip(free, visits):
        for s in (v['comm'], v['hail']):
            # the engine draws these byte for byte as Windows-1252 (CE converts Mac Roman only in its
            # dialog text routine), so anything past ASCII would show as some other letter
            if not s.isascii():
                raise SystemExit('not plain ASCII (the hail dialog would show it wrong): %r' % s)
        c, h = mr(v['comm']), mr(v['hail'])
        for s in (c, h):
            if len(s) > 255:
                raise SystemExit('longer than 255 bytes: %r' % s)
        if len(comm_lines(v['comm'])) > 4:
            raise SystemExit('more than the hail dialog\'s four lines: %r' % v['comm'])
        comm.append(c)
        hail.append(h)
        res.append(('përs', rid, cfg['name'], pers({'ship': ship, 'comm': len(comm), 'hail': len(hail),
                                                     'subtitle': cfg['subtitle']})))
    res.append(('STR#', 7100, 'Comm Quotes', str_list(comm)))
    res.append(('STR#', 7101, 'Hail Quotes', str_list(hail)))
    os.makedirs(os.path.dirname(out), exist_ok=True)
    data = write_rez(res)
    assert [(t, i, n, d) for t, i, n, d in read_rez(data)] == res
    open(out, 'wb').write(data)
    print('%s: %s, përs %s, ship %d, comm quotes %d-%d, hail quotes %d-%d' % (
        out, ed['game'], ', '.join(map(str, free)), ship, len(comm) - len(visits) + 1, len(comm),
        len(hail) - len(visits) + 1, len(hail)))


if __name__ == '__main__':
    main()
