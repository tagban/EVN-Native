#!/usr/bin/env python3
"""The resource reference and default-ID tables on evedit.net (reference.html, ids.html).

What each resource type is, field by field, is written by hand in site/design/ref/<game>/<type>.json
(game: evn, evo, ev; type: its code in ASCII, shïp as ship), in our own words. This script checks
those files and joins them with each base game's data:

    python3 site/design/extract_ref.py --check [files...]   check the notes (all of them by default)
    python3 site/design/extract_ref.py                       write generated/site-art/ref/

--check makes sure every byte of a record has a field, the sizes add up, links name known types, and
the layout agrees with the record sizes in Nova's own files and with the field boundaries in the
editing templates: ResForge's for Nova (MIT), Ambrosia's for EV Override and EV, read from the
archive's copies. Disagreements with a template are warnings; the rest are errors.

The build reads every record in the three base games, Nova (Community Edition), EV Override for Nova
and EV Classic for Nova, decodes it with the Nova layouts (the TCs are Nova data), and writes one
JSON file per game and type, plus types.json with the notes. generated/ is gitignored: nothing from
the games enters git.

    --nova "<EV Nova>/Nova Files"  --evo "<EV Override for Nova>/Nova Files"  --ev "<EV Classic for Nova>/Nova Files"
    --nova-templates <ResForge NovaTemplates.rsrc>  --evo-templates <Override Templates.rsrc>  --ev-templates <EV ResEdit Templates.rsrc>
"""
import argparse
import glob
import json
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
from nova_types import read_rez, read_fork, items, expand, layout  # noqa: E402

NOTES = os.path.join(HERE, 'ref')
OUT = os.path.join(ROOT, 'generated', 'site-art', 'ref')
GAMES = ['evn', 'evo', 'ev']
# Each data set: Nova CE's own Nova Files, and EV Override's and EV's from Ambrosia's own OS X releases,
# which run on Nova's engine and so are Nova data. Copy those out of the disk images with --evo-dmg and
# --ev-dmg (each data file's resource fork, as <name>.rsrc).
DATA = {
    'evn': os.path.join(ROOT, 'inputs', 'ce-full', 'extracted', 'EV Nova', 'Nova Files'),
    'evo': os.path.join(ROOT, 'generated', 'base-data', 'evo'),
    'ev': os.path.join(ROOT, 'generated', 'base-data', 'ev'),
}
# andrews05's conversions, the TCs the launcher plays, compared with Ambrosia's data
TC = {
    'evo': os.path.join(ROOT, 'inputs', 'tcs', 'evo', 'EV Override for Nova', 'Nova Files'),
    'ev': os.path.join(ROOT, 'inputs', 'tcs', 'ev-classic', 'EV Classic for Nova', 'Nova Files'),
}
TC_NAME = {'evo': 'EV Override for Nova', 'ev': 'EV Classic for Nova'}
EVEDIT = os.path.join(os.path.dirname(ROOT), 'EVEdit-Native', 'target', 'debug', 'evedit')
APP = {'evo': 'Escape Velocity Override.app', 'ev': 'Escape Velocity.app'}
TEMPLATES = {
    'evn': os.path.join(os.path.dirname(ROOT), 'EVEdit-Native', 'third_party', 'resforge', 'NovaTemplates.rsrc'),
    'evo': os.path.join(ROOT, 'generated', 'explain-bibles', '2778', 'Override Templates.rsrc'),
    'ev': os.path.join(ROOT, 'generated', 'explain-bibles', '1133', 'EV Bible ƒ', 'EV ResEdit Templates.rsrc'),
}
# The types each game has, in the order the reference lists them
TYPES = {
    'evn': ['shïp', 'shän', 'wëap', 'oütf', 'spöb', 'sÿst', 'gövt', 'düde', 'flët', 'përs', 'mïsn', 'crön',
            'chär', 'ränk', 'jünk', 'öops', 'nëbu', 'röid', 'bööm', 'spïn', 'dësc', 'cölr', 'ïntf'],
    'evo': ['shïp', 'wëap', 'oütf', 'spöb', 'sÿst', 'gövt', 'düde', 'flët', 'përs', 'mïsn', 'jünk', 'öops',
            'nëbu', 'spïn', 'dësc', 'dëqt', 'yëä®', 'dsïg', 'spït'],
    'ev': ['shïp', 'wëap', 'oütf', 'spöb', 'sÿst', 'gövt', 'düde', 'flët', 'përs', 'mïsn', 'jünk', 'öops',
           'nëbu', 'spïn', 'dësc', 'dsïg', 'spït'],
}
ASCII = str.maketrans('äëïöüÿ', 'aeiouy')
# Types a link may name without a page of their own here
OTHER = {'PICT', 'rlëD', 'rlë8', 'snd ', 'STR#', 'STR ', 'cicn', 'ppat', 'csüm', 'DITL', 'DLOG', 'mov', 'MooV', 'CURS', 'icl8', 'ICN#'}

SIZE = {'int8': 1, 'uint8': 1, 'flags8': 1, 'int16': 2, 'uint16': 2, 'hex16': 2, 'flags16': 2,
        'int32': 4, 'uint32': 4, 'hex32': 4, 'flags32': 4, 'color': 4, 'bits64': 8, 'point': 4, 'rect': 8}
SIZED = {'text', 'ncb', 'unused', 'bytes'}


def code_file(t):
    return t.replace('®', 'r').translate(ASCII).strip()


def ad_fork(data):
    """The resource fork of an AppleDouble file, or the data as it is."""
    if data[:4] != b'\x00\x05\x16\x07':
        return data
    n = struct.unpack_from('>H', data, 24)[0]
    for i in range(n):
        eid, off, ln = struct.unpack_from('>III', data, 26 + 12 * i)
        if eid == 2:
            return data[off:off + ln]
    return b''


def template_bounds(game):
    """{type: (field starts, size)} from the game's editing templates, or {} without them."""
    path = TEMPLATES[game]
    if not os.path.exists(path):
        return {}
    res = read_fork(ad_fork(open(path, 'rb').read()))
    tm = {n: items(d) for c, r, n, d in res if c == 'TMPL'}
    if game != 'evn':
        # Ambrosia's templates lay four words out as one RECT
        tm = {n: [(l, k) for l, k in seq] for n, seq in tm.items()}
    out = {}
    for t in TYPES[game]:
        if t not in tm:
            continue
        try:
            fields, size, _ = layout(expand(tm, t))
        except Exception:
            continue
        starts = set()
        for f in fields:
            if f.bit is not None or f.var_from is not None or f.kind == 'KEYB':
                continue
            if f.kind == 'RECT' and game != 'evn':
                starts.update(f.off + 2 * k for k in range(4))
            else:
                starts.add(f.off)
        out[t] = (starts, size)
    return out


def data_sizes(game):
    d = DATA[game]
    sizes = {}
    if not os.path.isdir(d):
        return sizes
    for f in sorted(os.listdir(d)):
        if f.endswith('.rez'):
            for code, rid, data in read_rez(open(os.path.join(d, f), 'rb').read()):
                sizes.setdefault(code, set()).add(len(data))
    return sizes


def field_size(f):
    if f['kind'] in SIZE:
        return SIZE[f['kind']]
    return f.get('size')


def check_one(path, game, tmpl, sizes, errors, warnings):
    def err(m):
        errors.append(f'{os.path.relpath(path, ROOT)}: {m}')

    def warn(m):
        warnings.append(f'{os.path.relpath(path, ROOT)}: {m}')
    try:
        n = json.load(open(path, encoding='utf-8'))
    except Exception as e:
        err(f'not JSON: {e}')
        return None
    t = n.get('type')
    if t not in TYPES[game]:
        err(f'type {t!r} is not one of {game}\'s')
        return None
    if code_file(t) + '.json' != os.path.basename(path):
        err(f'file should be named {code_file(t)}.json')
    for k in ('title', 'about', 'summary', 'ids', 'fields', 'mistakes'):
        if k not in n:
            err(f'missing "{k}"')
    if not isinstance(n.get('summary', []), list) or not all(isinstance(s, str) for s in n.get('summary', [])):
        err('"summary" must be a list of paragraphs')
    ids = n.get('ids', {})
    if not isinstance(ids, dict) or 'text' not in ids:
        err('"ids" needs at least "text"')
    for ln in n.get('linked', []):
        if not isinstance(ln, dict) or not {'type', 'id', 'what'} <= set(ln):
            err(f'linked entry needs type, id and what: {ln}')
        elif ln['type'] not in TYPES[game] and ln['type'] not in OTHER:
            err(f'linked type {ln["type"]!r} unknown')
    at, var, seen = 0, False, set()
    for i, f in enumerate(n.get('fields', [])):
        where = f'field {i} ({f.get("name")!r})'
        if not {'at', 'kind', 'name'} <= set(f):
            err(f'{where}: needs at, kind and name')
            continue
        kind = f['kind']
        if kind not in SIZE and kind not in SIZED and kind != 'cstr':
            err(f'{where}: unknown kind {kind!r}')
            continue
        if kind in SIZED and not isinstance(f.get('size'), int):
            err(f'{where}: a {kind} needs "size"')
            continue
        if kind == 'cstr':
            if var:
                err(f'{where}: only one cstr per record')
            var, at = True, 0
            if f['at'] != (n['fields'][i - 1]['at'] + field_size(n['fields'][i - 1]) if i else 0) and not isinstance(f['at'], int):
                err(f'{where}: bad offset')
            continue
        want = f'text+{at}' if var else at
        if f['at'] != want:
            err(f'{where}: at {f["at"]!r}, expected {want!r} (fields must cover every byte, in order)')
            at = int(str(f['at']).replace('text+', '')) if re.fullmatch(r'(text\+)?\d+', str(f['at'])) else at
        if not var:
            seen.add(at)
        at += field_size(f)
        for r in f.get('refs', []):
            if not (isinstance(r, list) and len(r) in (4, 5) and isinstance(r[0], int) and isinstance(r[1], int)
                    and isinstance(r[3], int) and (r[2] in TYPES[game] or r[2] in OTHER)):
                err(f'{where}: a ref is [low, high, type, add], with options last: {r}')
            elif len(r) == 5 and not (isinstance(r[4], dict) and set(r[4]) <= {'if', 'in', 'times'}
                                      and ('if' not in r[4] or (r[4]['if'] in [g['at'] for g in n['fields']] and isinstance(r[4].get('in'), list)))
                                      and isinstance(r[4].get('times', 1), int)):
                err(f'{where}: a ref\'s options are {{"if": <offset of another field>, "in": [values], "times": n}}: {r}')
        for b in f.get('bits', []):
            if not (isinstance(b, list) and len(b) in (2, 3) and re.fullmatch(r'0x[0-9A-F]+', str(b[0]))):
                err(f'{where}: a bit is ["0x0001", "name", "what it does"], with capital hex: {b}')
        if f.get('bits') and not kind.startswith(('flags', 'bits', 'hex', 'int', 'uint')):
            err(f'{where}: bits on a {kind}')
        for v in f.get('values', []):
            if not (isinstance(v, list) and len(v) == 2):
                err(f'{where}: a value is ["value or range", "meaning"]: {v}')
    size = n.get('size')
    if not var and size != at:
        err(f'size is {size!r} but the fields add up to {at}')
    if var and size is not None:
        err('a record with a cstr has "size": null')
    if game == 'evn' and t in sizes and not var and sizes[t] != {at}:
        err(f'Nova\'s own {t} records are {sorted(sizes[t])} bytes, the fields {at}')
    if t in tmpl and not var:
        starts, tsize = tmpl[t]
        if tsize != at:
            warn(f'the template\'s record is {tsize} bytes, the fields {at}')
        spare = [(f['at'], f['at'] + f['size']) for f in n.get('fields', []) if f.get('kind') == 'unused' and isinstance(f.get('at'), int)]
        missing = sorted(s for s in starts - seen if s < at and not any(a < s < b for a, b in spare))
        if missing:
            warn(f'no field starts at the template\'s offsets {missing}')
    for s in n.get('show', []):
        if s not in [f['at'] for f in n.get('fields', [])]:
            err(f'"show" names offset {s!r}, which no field starts at')
    return n


def check_topic(path, errors):
    try:
        n = json.load(open(path, encoding='utf-8'))
    except Exception as e:
        errors.append(f'{path}: not JSON: {e}')
        return
    for k in ('topic', 'title', 'about', 'sections'):
        if k not in n:
            errors.append(f'{os.path.relpath(path, ROOT)}: missing "{k}"')
    for i, s in enumerate(n.get('sections', [])):
        if 'title' not in s or not isinstance(s.get('paras', []), list):
            errors.append(f'{os.path.relpath(path, ROOT)}: section {i} needs a title, and paras as a list')
        t = s.get('table')
        if t and not (isinstance(t.get('head'), list) and all(isinstance(r, list) and len(r) == len(t['head']) for r in t.get('rows', []))):
            errors.append(f'{os.path.relpath(path, ROOT)}: section {i}: a table is {{head: [...], rows: [[...], ...]}}, rows as long as head')


def check(paths):
    errors, warnings, ok = [], [], 0
    by_game = {}
    for p in paths:
        game = os.path.basename(os.path.dirname(os.path.abspath(p)))
        if game not in GAMES:
            errors.append(f'{p}: not under site/design/ref/<game>/')
            continue
        by_game.setdefault(game, []).append(p)
    for game, ps in by_game.items():
        tmpl, sizes = template_bounds(game), (data_sizes('evn') if game == 'evn' else {})
        for p in sorted(ps):
            before = len(errors)
            if os.path.basename(p).startswith('topic-'):
                check_topic(p, errors)
                ok += len(errors) == before
                continue
            check_one(p, game, tmpl, sizes, errors, warnings)
            ok += len(errors) == before
    for w in warnings:
        print('warning:', w)
    for e in errors:
        print('error:', e)
    print(f'{ok} of {sum(len(ps) for ps in by_game.values())} files pass')
    return 1 if errors else 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--check', action='store_true')
    ap.add_argument('files', nargs='*')
    ap.add_argument('--evo-dmg', help="Ambrosia's Escape_Velocity_Override_OS_X.dmg: copy its data out first")
    ap.add_argument('--ev-dmg', help="Ambrosia's Escape_Velocity_OS_X.dmg: copy its data out first")
    ap.add_argument('--no-evedit', action='store_true', help="don't check the data with EV Edit's command line")
    a = ap.parse_args()
    if a.evo_dmg:
        copy_from_dmg(a.evo_dmg, 'evo')
    if a.ev_dmg:
        copy_from_dmg(a.ev_dmg, 'ev')
    if a.check:
        paths = a.files or sorted(glob.glob(os.path.join(NOTES, '*', '*.json')))
        return check(paths)
    return build()


BASE = {'evn': 'EV Nova (Community Edition)', 'evo': 'EV Override (Ambrosia, OS X)', 'ev': 'Escape Velocity (Ambrosia, OS X)'}
LINK_ID = re.compile(r'^(?:(?:the )?same ID|ID ([+−-]) ?(\d+))(?!\s*[\d×*])', re.I)


def read_named(data):
    """(type, id, name, bytes) for every resource in a .rez file."""
    assert data[:4] == b'BRGR'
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
            name = data[at + 10:at + 266].split(b'\0', 1)[0].decode('mac_roman')
            off, size, _ = entries[idx - base]
            out.append((code.decode('mac_roman'), rid, name, data[off:off + size]))
    return out


def data_files(d):
    """The data files in a folder, in the order the game reads them: .rez files, or resource forks
    copied out as .rsrc."""
    return [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.endswith(('.rez', '.rsrc'))]


def read_file(path):
    data = open(path, 'rb').read()
    if path.endswith('.rez'):
        return read_named(data)
    return [(code, rid, name, d) for code, rid, name, d in read_fork(data)]


def load_game(d):
    """{type: {id: (name, bytes)}}, later files winning, as the game reads them."""
    res = {}
    for path in data_files(d):
        for code, rid, name, data in read_file(path):
            res.setdefault(code, {})[rid] = (name, data)
    return res


def copy_from_dmg(dmg, game):
    """Copies a game's Nova Files out of Ambrosia's OS X disk image, mounted read-only for the purpose."""
    import subprocess
    import tempfile
    mnt = tempfile.mkdtemp(prefix='evref-')
    subprocess.run(['hdiutil', 'attach', '-readonly', '-nobrowse', '-noautoopen', '-mountpoint', mnt, dmg],
                   check=True, stdout=subprocess.DEVNULL)
    try:
        src = os.path.join(mnt, APP[game], 'Contents', 'Resources', 'Nova Files')
        os.makedirs(DATA[game], exist_ok=True)
        for f in sorted(os.listdir(src)):
            fork = os.path.join(src, f, '..namedfork', 'rsrc')
            if os.path.exists(fork) and os.path.getsize(fork) > 1000:
                with open(fork, 'rb') as a, open(os.path.join(DATA[game], f + '.rsrc'), 'wb') as b:
                    b.write(a.read())
    finally:
        subprocess.run(['hdiutil', 'detach', mnt], check=False, stdout=subprocess.DEVNULL)
    print(f'{game}: copied {len(os.listdir(DATA[game]))} data files from {os.path.basename(dmg)}')


def evedit_check(d, res, nova):
    """EV Edit's own reading of the data set: `evedit info` lists every file's resources, which must be
    the ones read here, and `evedit read` decodes every data record, whose numbers must match ours
    field by field. Returns a line saying how it went, or None without EV Edit."""
    import subprocess
    from concurrent.futures import ThreadPoolExecutor
    if not os.path.exists(EVEDIT):
        return None
    where, problems = {}, []
    for path in data_files(d):
        out = json.loads(subprocess.run([EVEDIT, 'info', path], capture_output=True, text=True).stdout)
        for t in out['summary']['types']:
            for r in t['resources']:
                where[(t['type'], r['id'])] = (path, r['name'], r['size'])
    ours = {(t, rid): (name, len(data)) for t, rs in res.items() for rid, (name, data) in rs.items()}
    for k in set(ours) ^ set(where):
        problems.append(f'{k[0]} {k[1]}: only {"EV Edit" if k in where else "this script"} lists it')
    jobs = [(t, rid) for t in nova for rid in res.get(t, {}) if (t, rid) in where]

    def read(job):
        t, rid = job
        r = subprocess.run([EVEDIT, 'read', where[job][0], t, str(rid)], capture_output=True, text=True)
        try:
            return job, json.loads(r.stdout)
        except ValueError:
            return job, None
    agree = differ = 0
    groups = {}
    with ThreadPoolExecutor(8) as pool:
        for (t, rid), out in pool.map(read, jobs):
            if not out or not out.get('ok'):
                problems.append(f'{t} {rid}: EV Edit couldn\'t read it')
                continue
            theirs = {f['offset']: f.get('value') for f in out['resource']['fields'] if isinstance(f.get('offset'), int)}
            fields = nova[t]['fields']
            for f, v in zip(fields, decode(fields, res[t][rid][1])):
                w = theirs.get(f['at']) if isinstance(f['at'], int) else None
                # numbers only (EV Edit shows some as true/false), the same bits whether read signed or not
                if f['kind'] in ('int8', 'int16', 'int32') and isinstance(v, int) and isinstance(w, int) and not isinstance(w, bool):
                    if (w - v) % (1 << (8 * field_size(f))) == 0:
                        agree += 1
                    else:
                        differ += 1
                        g = groups.setdefault((t, f['at'], f['name']), [0, (rid, w, v)])
                        g[0] += 1
    for p in problems[:8]:
        print('  EV Edit:', p)
    for (t, at, name), (n, (rid, w, v)) in sorted(groups.items(), key=lambda x: -x[1][0]):
        print(f'  EV Edit reads {t} {name} (offset {at}) differently in {n} records, e.g. {t} {rid}: {w} against {v}')
    return f'EV Edit listed {len(where)} resources and read {len(jobs)} records: {agree:,} numbers agree, {differ} differ'


def tc_diff(res, g):
    """Where andrews05's conversion differs from Ambrosia's data: {type: {only_tc, only_base, changed}}."""
    if g not in TC or not os.path.isdir(TC[g]):
        return None, None
    tc = load_game(TC[g])
    out = {}
    for t in sorted(set(res) | set(tc)):
        a, b = res.get(t, {}), tc.get(t, {})
        d = {'only_tc': sorted(set(b) - set(a)), 'only_base': sorted(set(a) - set(b)),
             'changed': sorted(i for i in set(a) & set(b) if a[i][1] != b[i][1]),
             'renamed': sorted(i for i in set(a) & set(b) if a[i][0] != b[i][0])}
        if any(d.values()):
            out[t] = d
        if d['only_tc']:
            d['tc_names'] = {str(i): b[i][0] for i in d['only_tc']}
    return out, tc


FMT = {'int8': 'b', 'uint8': 'B', 'flags8': 'B', 'int16': 'h', 'uint16': 'H', 'hex16': 'H', 'flags16': 'H',
       'int32': 'i', 'uint32': 'I', 'hex32': 'I', 'flags32': 'I', 'color': 'I', 'bits64': 'Q', 'point': 'hh', 'rect': 'hhhh'}


def cstring(b):
    return b.split(b'\0', 1)[0].decode('mac_roman').replace('\r', '\n')


def decode(fields, data):
    """Each field's value, in the order of `fields`: a number, text, or None for unused bytes."""
    out, base = [], 0
    for f in fields:
        at = f['at']
        if isinstance(at, str):
            at = base + int(at.split('+')[1])
        k = f['kind']
        if k == 'cstr':
            end = data.find(b'\0', at)
            end = len(data) if end < 0 else end
            out.append(None)            # the game's own prose isn't published, only its length
            base = end + 1
            continue
        size = field_size(f)
        chunk = data[at:at + size]
        if len(chunk) < size:
            out.append(None)
            continue
        if k in ('text', 'ncb'):
            out.append(cstring(chunk))
        elif k in ('unused', 'bytes'):
            out.append(None)
        else:
            v = struct.unpack('>' + FMT[k], chunk)
            if k == 'color':
                out.append('#%06x' % (v[0] & 0xffffff))
            elif k == 'bits64':
                out.append('%016X' % v[0])
            else:
                out.append(list(v) if len(v) > 1 else v[0])
    return out


def other_info(code, data):
    """A line on a resource the reference doesn't lay out field by field."""
    try:
        if code == 'PICT' and len(data) >= 10:
            t, l, b, r = struct.unpack_from('>hhhh', data, 2)
            return f'{r - l} × {b - t}'
        if code in ('rlëD', 'rlë8') and len(data) >= 16:
            w, h, depth, _, frames = struct.unpack_from('>HHHHH', data, 0)
            return f'{w} × {h}, {frames} frame{"s" * (frames != 1)}'
        if code == 'STR#' and len(data) >= 2:
            n = struct.unpack_from('>H', data, 0)[0]
            return f'{n} string{"s" * (n != 1)}'
        if code == 'cicn' and len(data) >= 56:
            t, l, b, r = struct.unpack_from('>hhhh', data, 6)
            return f'{r - l} × {b - t}'
    except struct.error:
        pass
    return ''


def is_set(f):
    """Whether an expression field sets bits (else it tests them), from what the notes say it is."""
    d = (f.get('desc') or '').lower()
    if 'set expression' in d[:120] and 'test expression' not in d[:120]:
        return True
    if 'test expression' in d[:120]:
        return False
    return bool(re.search(r'^on|set|purchase|capture|retire|explore|success|fail|accept|refuse|abort|done|start|end',
                          f['name'], re.I)) and not re.search(r'avail|appear|active|test|require', f['name'], re.I)


BIT = re.compile(r'(?<![A-Za-z0-9])b(\d{1,4})(?!\d)', re.I)


def build(use_evedit=True):
    notes = {g: {} for g in GAMES}
    topics = {g: [] for g in GAMES}
    for g in GAMES:
        for p in sorted(glob.glob(os.path.join(NOTES, g, '*.json'))):
            n = json.load(open(p, encoding='utf-8'))
            if os.path.basename(p).startswith('topic-'):
                topics[g].append(n)
            else:
                notes[g][n['type']] = n
    if check(sorted(glob.glob(os.path.join(NOTES, '*', '*.json')))):
        sys.exit('Fix the notes first.')
    os.makedirs(OUT, exist_ok=True)
    for old in glob.glob(os.path.join(OUT, '*.json')):
        os.remove(old)

    def dump(name, obj):
        with open(os.path.join(OUT, name), 'w', encoding='utf-8') as f:
            json.dump(obj, f, ensure_ascii=False, separators=(',', ':'))
        return os.path.getsize(os.path.join(OUT, name))

    for g in GAMES:
        dump(f'types-{g}.json', {'game': g, 'types': [notes[g][t] for t in TYPES[g] if t in notes[g]],
                                 'topics': topics[g]})

    nova = notes['evn']
    total = 0
    for g in GAMES:
        if not os.path.isdir(DATA[g]) or not data_files(DATA[g]):
            print(f'{g}: no data at {DATA[g]}; its ID tables are left out')
            continue
        res = load_game(DATA[g])
        checked = evedit_check(DATA[g], res, nova) if use_evedit else None
        if checked:
            print(f'{g}: {checked}')
        diff, tc = tc_diff(res, g)
        recs, by, bits = {}, {}, {}
        for t, n in nova.items():
            fields = n['fields']
            for rid, (name, data) in sorted(res.get(t, {}).items()):
                vals = decode(fields, data)
                rec = {'id': rid, 'name': name, 'v': vals}
                if tc is not None:
                    # the same record in the TC the launcher plays: absent, or the fields that differ there
                    other = tc.get(t, {}).get(rid)
                    if other is None:
                        rec['tc'] = 0
                    else:
                        tv = decode(fields, other[1])
                        d = [[i, b] for i, (a, b) in enumerate(zip(vals, tv)) if a != b and fields[i]['kind'] not in ('unused', 'bytes', 'cstr')]
                        if other[0] != name:
                            d.append([-1, other[0]])
                        if t == 'dësc' and cstring(other[1]) != cstring(data):
                            d.append([-2, len(cstring(other[1]))])
                        if d:
                            rec['tc'] = d
                if t == 'dësc':
                    rec['len'] = len(cstring(data))
                recs.setdefault(t, []).append(rec)
                at = {f['at']: v for f, v in zip(fields, vals)}
                for i, (f, v) in enumerate(zip(fields, vals)):
                    if isinstance(v, int):
                        for lo, hi, tt, add, *opt in f.get('refs', []):
                            o = opt[0] if opt else {}
                            if 'if' in o and at.get(o['if']) not in o['in']:
                                continue
                            target = v * o.get('times', 1) + add
                            if lo <= v <= hi and target in res.get(tt, {}):
                                by.setdefault((tt, target), []).append([t, rid, i])
                                break
                    elif f['kind'] == 'ncb' and v:
                        set_expr = is_set(f)
                        for m in BIT.finditer(v):
                            b = int(m.group(1))
                            if b < 10000:
                                bits.setdefault(b, [[], []])[1 if set_expr else 0].append([t, rid, i])
                for k, ln in enumerate(n.get('linked', [])):
                    m = LINK_ID.match(ln['id'])
                    if not m:
                        continue
                    add = 0 if not m.group(1) else int(m.group(2)) * (1 if m.group(1) == '+' else -1)
                    if rid + add in res.get(ln['type'], {}):
                        rec.setdefault('links', []).append([ln['type'], rid + add, k])
                        by.setdefault((ln['type'], rid + add), []).append([t, rid, -1 - k])
        for t, rs in recs.items():
            for r in rs:
                if (t, r['id']) in by:
                    r['by'] = by[(t, r['id'])]
            total += dump(f'ids-{g}-{code_file(t)}.json', {'game': g, 'type': t, 'records': rs})
        other = {}
        for t in sorted(res):
            if t in nova:
                continue
            other[t] = [[rid, name, len(data), other_info(t, data)] + ([by[(t, rid)]] if (t, rid) in by else [])
                        for rid, (name, data) in sorted(res[t].items())]
        total += dump(f'ids-{g}-other.json', {'game': g, 'types': other})
        total += dump(f'bits-{g}.json', {'game': g, 'bits': {str(b): v for b, v in sorted(bits.items())}})
        # Every resource's name, for links: {type: [[id, name], ...]}
        names = {t: [[r['id'], r['name']] for r in rs] for t, rs in recs.items()}
        names.update({t: [[r[0], r[1]] for r in rows] for t, rows in other.items()})
        dump(f'ids-{g}.json', {'game': g, 'title': BASE[g], 'data': sorted(recs), 'names': names,
                               'checked': checked, 'tc': TC_NAME.get(g), 'diff': diff})
        print(f'{g}: {sum(len(v) for v in recs.values())} records in {len(recs)} types, '
              f'{sum(len(v) for v in other.values())} other resources, {len(bits)} control bits')
    print(f'{total / 1e6:.1f} MB of ID tables in {os.path.relpath(OUT, ROOT)}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
