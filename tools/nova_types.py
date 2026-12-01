#!/usr/bin/env python3
"""Field tables for EV Nova's resource types, from ResForge's Nova templates.

ResForge (https://github.com/andrews05/ResForge, MIT, (c) 2024 Andrew Simmonds) describes each Nova
resource type with a TMPL resource in Plugins/Sources/NovaTools/Templates.rsrc. This script reads
those templates and writes docs/plugin-types-nova.md: every field of every type, with its byte
offset and size.

    python3 tools/nova_types.py <Templates.rsrc> [--check "<EV Nova>/Nova Files"] [--out docs/plugin-types-nova.md]

--check reads Nova's own .rez files and fails if any type's computed size differs from the size of
its records there.
"""
import argparse, os, re, struct, sys

TYPES = ['bööm', 'chär', 'cölr', 'crön', 'dësc', 'düde', 'flët', 'gövt', 'ïntf', 'jünk', 'mïsn',
         'nëbu', 'öops', 'oütf', 'përs', 'ränk', 'röid', 'shän', 'shïp', 'spïn', 'spöb', 'sÿst', 'wëap']

ABOUT = {
    'bööm': 'an explosion: its sprite, sound and frame rate',
    'chär': 'a starting character: ship, money, date, location, opening text',
    'cölr': 'interface colours and fonts',
    'crön': 'a timed event: when it can happen, what it changes, news it posts',
    'dësc': 'a description: text shown for a ship, outfit, planet, mission and more',
    'düde': 'a mix of ships that appear together, with their government and AI',
    'flët': 'a fleet: a lead ship, escorts, government, where it appears',
    'gövt': 'a government: its allies, enemies, behaviour and crimes',
    'ïntf': 'the status bar\'s layout',
    'jünk': 'a commodity sold only in some places',
    'mïsn': 'a mission: where it\'s offered, its goals, cargo, ships and results',
    'nëbu': 'a nebula: its area of the map and its pictures',
    'öops': 'a planetary event: a price change or disaster on a stellar object',
    'oütf': 'an outfit: anything that can be bought and fitted to a ship',
    'përs': 'a named person: a unique ship with its own pilot and messages',
    'ränk': 'a rank with a government: pay, title and what it unlocks',
    'röid': 'an asteroid type: strength, debris and sprite',
    'shän': 'a ship\'s graphics: sprites and layers (lights, engines, shields), exit points',
    'shïp': 'a ship: its performance, defences, weapons, price and availability',
    'spïn': 'a sprite: which `rlëD` (or PICT) it uses, frame size and grid',
    'spöb': 'a stellar object: a planet or station, what it offers, its defences',
    'sÿst': 'a star system: position, links, stellar objects, traffic',
    'wëap': 'a weapon: damage, speed, guidance, graphics, sounds',
}

def mr(b):
    return b.decode('mac_roman')

def read_fork(data):
    doff, moff = struct.unpack_from('>II', data, 0)
    tl, nl = struct.unpack_from('>HH', data, moff + 24)
    ntypes = (struct.unpack_from('>h', data, moff + tl)[0] + 1) & 0xffff
    out = []
    for t in range(ntypes):
        code, cnt1, rl = struct.unpack_from('>4sHH', data, moff + tl + 2 + 8 * t)
        for r in range(cnt1 + 1):
            rid, noff, ao = struct.unpack_from('>hhI', data, moff + tl + rl + 12 * r)
            off = ao & 0xffffff
            name = ''
            if noff != -1:
                ln = data[moff + nl + noff]
                name = mr(data[moff + nl + noff + 1:moff + nl + noff + 1 + ln])
            size = struct.unpack_from('>I', data, doff + off)[0]
            out.append((mr(code), rid, name, data[doff + off + 4:doff + off + 4 + size]))
    return out

def read_rez(data):
    assert data[:4] == b'BRGR'
    _, base, n = struct.unpack_from('<III', data, 12)
    entries = [struct.unpack_from('<III', data, 24 + 12 * i) for i in range(n)]
    mo = entries[-1][0]
    tl, ntypes = struct.unpack_from('>II', data, mo)
    out = []
    for t in range(ntypes):
        code, rl, cnt = struct.unpack_from('>4sII', data, mo + tl + 12 * t)
        for r in range(cnt):
            idx, _, rid = struct.unpack_from('>I4sh', data, mo + rl + 266 * r)
            off, size, _ = entries[idx - base]
            out.append((mr(code), rid, data[off:off + size]))
    return out

def items(b):
    i, out = 0, []
    while i < len(b):
        n = b[i]
        label = mr(b[i + 1:i + 1 + n])
        i += 1 + n
        out.append((label, mr(b[i:i + 4])))
        i += 4
    return out

# Byte sizes of ResForge's field kinds (TemplateParser.swift's registry).
FIXED = {
    'DBYT': 1, 'UBYT': 1, 'HBYT': 1, 'KBYT': 1, 'KUBT': 1, 'KHBT': 1, 'BFLG': 1, 'BORV': 1,
    'BB08': 1, 'CHAR': 1, 'FBYT': 1, 'BHEX': 1,
    'DWRD': 2, 'UWRD': 2, 'HWRD': 2, 'KWRD': 2, 'KUWD': 2, 'KHWD': 2, 'WFLG': 2, 'WORV': 2,
    'WB16': 2, 'WCOL': 2, 'RSID': 2, 'FWID': 2, 'FXYZ': 2, 'SFRC': 2, 'FWRD': 2, 'BOOL': 2,
    'OCNT': 2, 'ZCNT': 2, 'WHEX': 2,
    'DLNG': 4, 'ULNG': 4, 'HLNG': 4, 'KLNG': 4, 'KULG': 4, 'KHLG': 4, 'LFLG': 4, 'LORV': 4,
    'LB32': 4, 'LCOL': 4, 'PNT ': 4, 'FIXD': 4, 'FRAC': 4, 'REAL': 4, 'DATE': 4, 'FLNG': 4,
    'LRID': 4, 'LHEX': 4, 'TNAM': 4,
    'COLR': 6,
    'RECT': 8, 'QB64': 8, 'DQWD': 8, 'UQWD': 8, 'DOUB': 8, 'QORV': 8,
}
NODATA = {'CASE', 'CASR', 'DVDR', 'RREF', 'PACK', 'KEYE', 'LSTE', 'SKPE', 'BNDN', 'LNDN',
          'KRID', 'RNAM', 'LSTB', 'LSTC', 'LSTS', 'LSTZ', 'FCNT'}
VARIABLE = {'CSTR', 'ECST', 'OCST', 'PSTR', 'BSTR', 'ESTR', 'OSTR', 'USTR', 'HEXD'}
BITS = {'BB': 8, 'BF': 8, 'WB': 16, 'WF': 16, 'LB': 32, 'LF': 32, 'QB': 64, 'QF': 64}

def nnn(kind):
    return int(kind[1:], 16)

def kind_size(kind):
    """Bytes for a field kind, or None for a bit field, or 0 for a non-data element."""
    if kind in FIXED:
        return FIXED[kind]
    if kind in VARIABLE:
        return -1
    if kind in NODATA or kind == 'TMPL':
        return 0
    if kind in ('WBIT', 'BBIT', 'LBIT', 'QBIT'):
        return None
    if re.fullmatch(r'[A-Z]{2}(?!00)[0-9]{2}', kind) and kind[:2] in BITS:
        return None
    if re.fullmatch(r'[A-Za-z](?!000)[0-9][0-9A-F]{2}', kind) and kind[0] in 'CPHFTUn':
        return nnn(kind)
    raise ValueError('unknown field kind ' + kind)

def bits_of(kind):
    if kind.endswith('BIT'):
        return {'B': 8, 'W': 16, 'L': 32, 'Q': 64}[kind[0]], 1
    return BITS[kind[:2]], int(kind[2:])

class Field:
    def __init__(self, label, kind, off, size, bit=None):
        self.label, self.kind, self.off, self.size, self.bit = label, kind, off, size, bit
        self.options = []
        self.var_from = None

def split_label(label):
    """'Name=meta' on the first line; any further lines are a note, kept with the name."""
    first, _, note = label.replace('\r', '\n').partition('\n')
    name, _, meta = first.partition('=')
    note = ' '.join(note.split())
    return (name.strip() + (f' ({note})' if note else '')), meta.strip()

def expand(tm, name):
    """Template items with TMPL includes and Rnnn repeats expanded."""
    src = list(tm[name])
    out = []
    i = 0
    def one(i):
        label, kind = src[i]
        if kind == 'TMPL':
            return expand(tm, label), i + 1
        if re.fullmatch(r'R(?!000)[0-9][0-9A-F]{2}', kind):
            count = nnn(kind)
            start = int(split_label(label)[1] or 1) if split_label(label)[1].isdigit() else 1
            inner, j = one(i + 1)
            rep = []
            for k in range(count):
                rep += [(l.replace('*', str(k + start)), t) for l, t in inner]
            return rep, j
        return [(label, kind)], i + 1
    while i < len(src):
        got, i = one(i)
        out += got
    return fixed_lists(out)

def fixed_lists(seq):
    """FCNT (count in its label) + LSTC ... LSTE: the list's items, written out count times."""
    out, i = [], 0
    while i < len(seq):
        label, kind = seq[i]
        if kind == 'FCNT' and i + 1 < len(seq) and seq[i + 1][1] in ('LSTC', 'LSTB'):
            m = re.match(r'\s*(\d+)', label) or re.match(r'\s*(\d+)', split_label(label)[1])
            count = int(m.group(1))
            listname = split_label(seq[i + 1][0])[0]
            depth, j = 0, i + 1
            while j < len(seq):
                if seq[j][1] in ('LSTB', 'LSTC', 'LSTS', 'LSTZ'):
                    depth += 1
                elif seq[j][1] == 'LSTE':
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            body = fixed_lists(seq[i + 2:j])
            for k in range(count):
                out += [(f'{listname} {k + 1}: {l}' if t not in ('CASE', 'CASR') else l, t) for l, t in body]
            i = j + 1
            continue
        out.append((label, kind))
        i += 1
    return out

def layout(seq):
    """Walk expanded items; returns fields, total size, and per-key-section sizes."""
    fields, off, bitacc = [], 0, None   # bitacc: [unit_bits, used_bits, start_off]
    var_from = None                     # offset where a variable-length field starts
    sections, sec_start, last = [], None, None
    i = 0
    while i < len(seq):
        label, kind = seq[i]
        name, meta = split_label(label)
        if kind in ('CASE', 'CASR'):
            if last is not None:
                last.options.append((name, meta, kind))
            i += 1
            continue
        if kind == 'KEYB':
            # Keyed sections: one applies, chosen by the preceding key's value. Measure each.
            depth, j, secs, cur = 0, i, [], []
            while j < len(seq):
                l2, k2 = seq[j]
                if k2 == 'KEYB':
                    if depth == 0:
                        cur = [(l2, k2)]
                    else:
                        cur.append((l2, k2))
                    depth += 1
                elif k2 == 'KEYE':
                    depth -= 1
                    if depth == 0:
                        secs.append(cur[1:])
                        if j + 1 < len(seq) and seq[j + 1][1] == 'KEYB':
                            j += 1
                            continue
                        break
                    cur.append((l2, k2))
                else:
                    cur.append((l2, k2))
                j += 1
            sizes = []
            for k, sec in enumerate(secs):
                f2, s2, _ = layout(sec)
                sizes.append(s2)
                if k == 0:
                    for f in f2:
                        f.off += off
                        fields.append(f)
            keyname = split_label(seq[i][0])
            sections.append((off, sizes, [split_label(s[0][0])[0] if s else '' for s in []]))
            if secs:
                fields.append(Field(f'(keyed: {len(secs)} layouts, {"same size" if len(set(sizes)) == 1 else "sizes " + str(sizes)}; first shown)', 'KEYB', off, 0))
                off += sizes[0]
            i = j + 1
            continue
        size = kind_size(kind)
        if size is None:
            unit, nbits = bits_of(kind)
            if bitacc is None or bitacc[0] != unit:
                bitacc = [unit, 0, off]
                off += unit // 8
            f = Field(name, kind, bitacc[2], unit // 8, bit=(bitacc[1], nbits))
            bitacc[1] += nbits
            if bitacc[1] >= unit:
                bitacc = None
            if kind[1] != 'F':
                fields.append(f)
                last = f
            i += 1
            continue
        bitacc = None
        if size == -1:
            f = Field(name, kind, off, None)
            f.var_from = var_from
            fields.append(f)
            last = f
            var_from = off if var_from is None else var_from
            i += 1
            continue
        if size or kind not in NODATA:
            f = Field(name, kind, off, size)
            f.var_from = var_from
            if kind == 'RSID' and meta:
                f.ref = meta
            fields.append(f)
            last = f
            off += size
        i += 1
    return fields, off, sections

KIND_NAME = {
    'DBYT': 'int8', 'UBYT': 'uint8', 'HBYT': 'hex8', 'KBYT': 'int8', 'BFLG': 'flag8', 'BORV': 'flags8',
    'BB08': 'bits8', 'DWRD': 'int16', 'UWRD': 'uint16', 'HWRD': 'hex16', 'KWRD': 'int16',
    'WFLG': 'flag16', 'WORV': 'flags16', 'WB16': 'bits16', 'WCOL': 'colour15', 'RSID': 'id',
    'DLNG': 'int32', 'ULNG': 'uint32', 'HLNG': 'hex32', 'LFLG': 'flag32', 'LORV': 'flags32',
    'LB32': 'bits32', 'LCOL': 'colour24', 'PNT ': 'point', 'RECT': 'rect', 'QB64': 'bits64',
    'COLR': 'colour48', 'FIXD': 'fixed16.16', 'BOOL': 'bool16',
}

def kind_text(f):
    k = f.kind
    if f.bit is not None:
        return f'bits {f.bit[0]}–{f.bit[0] + f.bit[1] - 1}' if f.bit[1] > 1 else f'bit {f.bit[0]}'
    if k in ('CSTR', 'ECST', 'OCST'):
        return 'text, zero-terminated'
    if k in ('PSTR', 'BSTR'):
        return 'pstring'
    if k[0] == 'C' and k not in KIND_NAME:
        return f'text[{f.size}]'
    if k[0] == 'P' and k not in KIND_NAME:
        return f'pstring[{f.size}]'
    if k[0] == 'n':
        return f'NCB[{f.size}]'
    if k[0] in 'FH' and k not in KIND_NAME:
        return f'unused[{f.size}]' if k[0] == 'F' else f'bytes[{f.size}]'
    return KIND_NAME.get(k, k)

def md_escape(s):
    return ' '.join(s.split()).replace('|', '\\|').replace('`', "'")

def options_text(f):
    if not f.options:
        return ''
    parts = []
    for name, meta, kind in f.options[:12]:
        parts.append(f'{name} = {meta}' if meta else name)
    more = len(f.options) - 12
    return '; '.join(parts) + (f'; and {more} more' if more > 0 else '')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('templates')
    ap.add_argument('--check')
    ap.add_argument('--out', default='docs/plugin-types-nova.md')
    a = ap.parse_args()
    res = read_fork(open(a.templates, 'rb').read())
    tm = {nm: items(d) for code, rid, nm, d in res if code == 'TMPL'}

    real = {}
    if a.check:
        for f in sorted(os.listdir(a.check)):
            if f.endswith('.rez'):
                for code, rid, d in read_rez(open(os.path.join(a.check, f), 'rb').read()):
                    real.setdefault(code, set()).add(len(d))

    out, bad = [], 0
    out.append('# EV Nova resource types, field by field\n')
    out.append('Generated by `tools/nova_types.py` from the Nova templates in '
               '[ResForge](https://github.com/andrews05/ResForge) (`Plugins/Sources/NovaTools/Templates.rsrc`, '
               'MIT licence, © 2024 Andrew Simmonds). Don\'t edit it by hand; rerun the script.\n')
    out.append('How these resources are stored, and how plug-ins use them, is in '
               '[plugin-format.md](plugin-format.md). All numbers are big-endian. Offsets and sizes are in bytes. '
               'An `id` field names another resource by its ID; where the template says which type, it\'s given. '
               'Options list the values a field\'s template names; a range such as `128..2175` is written as '
               'ResForge has it.\n')
    out.append('| Type | What it is | Record size |\n| --- | --- | --- |')
    summary_at = len(out)
    rows = []
    for t in TYPES:
        fields, size, _ = layout(expand(tm, t))
        sizes = real.get(t)
        check = ''
        if sizes is not None:
            if sizes != {size} and t != 'dësc':
                check = f' (Nova\'s files: {sorted(sizes)})'
                bad += 1
        rows.append(f'| [`{t}`](#{t}) | {ABOUT[t]} | {"variable" if t == "dësc" else size}{check} |')
        out.append(f'\n## {t}\n\n{ABOUT[t][0].upper() + ABOUT[t][1:]}. '
                   + ('A variable size: fixed fields, then text.' if t == 'dësc' else f'{size} bytes.') + '\n')
        out.append('| Offset | Size | Kind | Field | Options |\n| ---: | ---: | --- | --- | --- |')
        for f in fields:
            ref = getattr(f, 'ref', '')
            label = md_escape(f.label) + (f' → {md_escape(ref)}' if ref else '')
            sz = '' if f.bit is not None and f.bit[0] else (str(f.size) if f.size else ('varies' if f.size is None else ''))
            at = str(f.off) if f.var_from is None else f'text end + {f.off - f.var_from}'
            out.append(f'| {at} | {sz} | {kind_text(f)} | {label} | {md_escape(options_text(f))} |')
    out[summary_at:summary_at] = rows
    open(a.out, 'w').write('\n'.join(out) + '\n')
    if a.check:
        print(f'checked against {a.check}: {len(TYPES) - bad} of {len(TYPES)} types match', file=sys.stderr)
    return 1 if bad else 0

if __name__ == '__main__':
    sys.exit(main())
