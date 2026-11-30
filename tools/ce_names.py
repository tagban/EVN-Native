"""Names for EV Nova's functions and globals, from EV Nova Community Edition's symbol map.

  python3 tools/ce_names.py --ce <EV-Nova-CE checkout> [--meta meta/EV_Nova.ce-r4.meta.json]

CE's sym.cpp names the original game's functions and globals it patches or calls
(`SETCGLOB(0x004d44e4, nv_Something);`). CE's repository has no license, so the names are not
copied into this one: this reads them from a local checkout and writes
generated/names/<build>.json ({"0x...": "name"}), with each name marked as a function when the
metadata has a function at that address. Debug traces and Ghidra labels read that file.
"""
import argparse
import json
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SYM = re.compile(r'^\s*SET[A-Z]*\s*\(\s*(0x[0-9A-Fa-f]+)\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ce', required=True, help='a checkout of github.com/andrews05/EV-Nova-CE')
    ap.add_argument('--meta', default=os.path.join(ROOT, 'meta', 'EV_Nova.ce-r4.meta.json'))
    args = ap.parse_args()

    names = {}
    with open(os.path.join(args.ce, 'sym.cpp'), encoding='utf-8', errors='replace') as f:
        for line in f:
            m = SYM.match(line)
            if m:
                names[int(m.group(1), 16)] = m.group(2)

    functions, build = set(), 'ce-r4'
    if os.path.exists(args.meta):
        with open(args.meta) as f:
            meta = json.load(f)
        functions = {fn['entry'] for fn in meta['functions']}
        build = meta['build']

    out = {'build': build, 'source': 'EV-Nova-CE sym.cpp', 'functions': {}, 'globals': {}}
    for addr, name in sorted(names.items()):
        out['functions' if addr in functions else 'globals']['0x%08x' % addr] = name
    path = os.path.join(ROOT, 'generated', 'names', '%s.json' % build)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w') as f:
        json.dump(out, f, indent=1)
    print('%s: %d functions, %d globals' % (path, len(out['functions']), len(out['globals'])))


if __name__ == '__main__':
    main()
