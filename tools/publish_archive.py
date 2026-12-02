#!/usr/bin/env python3
"""Publish a converter run as the archive: its files on R2 (files.evedit.net), its index.json on R2
and DreamHost (site/design/spec.md, "Where the files live").

    python3 tools/publish_archive.py <run>            check everything and write the publish folder
    python3 tools/publish_archive.py <run> --upload   then send it: files, then the lists, then
                                                      index.json to R2, then index.json to DreamHost

<run> is an evn-convert output folder (index.json, <category>/<file>, pictures/, originals/). For
each item it sends what index.json names, so the index never names a file that isn't there:
- `path`: our file, from <run>/<category>/<file>
- `source.path`: the original, from <run>/originals/<category>/ (the zipped ones) or the Ambrosia
  archive on /Volumes/Nope (EVN_Files, EVO_Files or EV_Files, by `filed_with`, else `game`)
- `picture.path`: its picture, from <run>/pictures/
Every file is checked against its size and SHA-256, and its address against the SHA-256's start.

--hold-note TEXT (repeatable) holds back the ported items whose notes contain TEXT, and --hold-id
IDS (repeatable; ids split by commas or spaces) the ported items named, with --hold-why saying why:
they're published as they were before porting (their entry in --base, an earlier run's index.json,
status needs-port, and its files from that run's folder), so they show as still to port and only
their original is offered.

--withdraw-id IDS (repeatable) takes items off the archive altogether: no entry in index.json, none
of their files sent, in no list, and not in the summary's left_out (a later run that leaves them
out itself names them there). Nothing in the index says they were there or why (content that
mustn't be offered). Their files already on R2 stay there until deleted by hand (rclone deletefile).
An id the run doesn't have at all (the converter leaves 1123 out itself) is only noted, so the same
--withdraw-id can go on every publish as a safeguard.

Beside index.json it writes, as site/api reads them:
- archive/ids.txt     every item's id, one per line (what the ratings service accepts)
- archive/sha256.txt  "<sha256> <id>" for every file of ours and every original
- archive/porting.json  the porting tracker's counts (format 1)

The publish folder is generated/publish/<run name>/. --upload needs rclone's remote "evedit"
(tools/mirror.py says how to set it up) and ssh host "evedit" for DreamHost; --r2-only skips
DreamHost.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
from datetime import datetime, timezone

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REMOTE = 'evedit:evedit'
SSH_HOST = 'evedit'
SITE_DIR = 'evedit.net/archive'
NOPE = '/Volumes/Nope'
ORIGINALS = {'EV Nova': 'EVN_Files', 'EV Override': 'EVO_Files', 'Escape Velocity': 'EV_Files'}
FOREVER = 'Cache-Control: public, max-age=31536000, immutable'
FRESH = 'Cache-Control: no-cache'
GAMES = [('EV Nova', 'evn', "Ambrosia's EV Nova add-ons"),
         ('Escape Velocity', 'ev', "Ambrosia's EV add-ons"),
         ('EV Override', 'evo', "Ambrosia's EV Override add-ons")]
# index.json's statuses as the tracker counts them (porting.json, format 1)
COUNT = {'converted': 'converted', 'ported': 'ported', 'tested': 'tested', 'missing': 'missing',
         'unsupported': 'failed', 'error': 'failed', 'needs-port': 'todo',
         'asis': 'skipped', 'page': 'skipped', 'not-a-plugin': 'skipped'}


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def first(*paths):
    for p in paths:
        if os.path.isfile(p):
            return p
    return None


def files_of(run, item):
    """(key, local path, size, sha256) for each file the item names."""
    out = []
    cat = item.get('category', '')
    if item.get('path'):
        local = first(os.path.join(run, cat, item['file']), os.path.join(run, cat.split('/')[-1], item['file']))
        out.append((item['path'], local, item.get('size'), item.get('sha256')))
    src = item.get('source') or {}
    if src.get('path'):
        game = item.get('filed_with') or item.get('game')
        local = first(os.path.join(run, 'originals', cat, src['file']),
                      os.path.join(NOPE, ORIGINALS.get(game, ''), cat, src['file']))
        out.append((src['path'], local, src.get('size'), src.get('sha256')))
    pic = item.get('picture') or {}
    if pic.get('path'):
        local = first(os.path.join(run, 'pictures', pic['file']))
        out.append((pic['path'], local, pic.get('size'), pic.get('sha256')))
    return out


def porting(items, updated, whys):
    archives, failed = [], []
    for game, target, frm in GAMES:
        a = {'game': game, 'target': target, 'from': frm, 'files': 0, 'converted': 0, 'ported': 0,
             'tested': 0, 'missing': 0, 'failed': 0, 'skipped': 0, 'todo': 0}
        for i in items:
            if i['game'] != game:
                continue
            a['files'] += 1
            a[COUNT[i['status']]] += 1
            if COUNT[i['status']] == 'failed':
                file = (i.get('source') or {}).get('file', i['id'])
                why = whys.get(file) or ((i.get('unopened') or [{}])[0].get('why') or 'the converter could not make it')
                failed.append({'game': game, 'target': target, 'file': file,
                               'why': why if len(why) <= 120 else why[:119] + '…'})
        archives.append(a)
    return {'format': 1, 'updated': updated, 'archives': archives, 'failed': failed}


def run_cmd(cmd):
    print('$', ' '.join(cmd))
    subprocess.run(cmd, check=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('run')
    ap.add_argument('--base', help="an earlier run's index.json, for --hold-note and --hold-id")
    ap.add_argument('--hold-note', action='append', help='hold back ported items whose notes contain this (repeatable)')
    ap.add_argument('--hold-id', action='append', help='hold back these ported items (ids, by commas or spaces; repeatable)')
    ap.add_argument('--hold-why', default="ported, but it points at sprites it doesn't carry",
                    help='why the --hold-id items are held, for index.json')
    ap.add_argument('--withdraw-id', action='append',
                    help='take these items off the archive altogether (ids, by commas or spaces; repeatable)')
    ap.add_argument('--upload', action='store_true')
    ap.add_argument('--r2-only', action='store_true')
    args = ap.parse_args()

    run = os.path.abspath(args.run)
    index = json.load(open(os.path.join(run, 'index.json')))
    items = index['items']

    withdraw = {x for a in args.withdraw_id or [] for x in a.replace(',', ' ').split()}
    gone = []
    if withdraw:
        left_out = index['summary'].get('left_out') or []
        missing = sorted(withdraw - {i['id'] for i in items} - {str(x.get('id')) for x in left_out})
        if missing:  # the converter already leaves them out: nothing to take off, and that's fine
            print('--withdraw-id: not in this run, already out: %s' % ' '.join(missing), file=sys.stderr)
        if 'left_out' in index['summary']:  # a run that left it out itself: not named there either
            index['summary']['left_out'] = [x for x in left_out if str(x.get('id')) not in withdraw]
        gone = [i for i in items if i['id'] in withdraw]
        items = [i for i in items if i['id'] not in withdraw]
        index['items'] = items
        index['summary']['items'] = len(items)

    held = []
    hold_ids = {x for a in args.hold_id or [] for x in a.replace(',', ' ').split()}
    if hold_ids & withdraw:
        sys.exit('both held and withdrawn: %s' % ' '.join(sorted(hold_ids & withdraw)))
    if args.hold_note or hold_ids:
        if not args.base:
            sys.exit('--hold-note and --hold-id need --base (an earlier run whose entries are from before porting)')
        base = {i['id']: i for i in json.load(open(args.base))['items']}
        status = {i['id']: i['status'] for i in items}
        wrong = sorted(x for x in hold_ids if status.get(x) != 'ported')
        if wrong:
            sys.exit('--hold-id: not ported items in this run: %s' % ' '.join(wrong))
        for n, i in enumerate(items):
            if i['status'] == 'ported' and (i['id'] in hold_ids or
                                            any(t in s for t in args.hold_note or [] for s in i.get('notes') or [])):
                b = base.get(i['id'])
                if not b or b['status'] != 'needs-port' or b.get('path'):
                    sys.exit('%s: no entry from before porting in --base' % i['id'])
                items[n] = b
                held.append(i['id'])
    base_run = os.path.dirname(os.path.abspath(args.base)) if held else run
    unknown = sorted({i['status'] for i in items} - set(COUNT))
    if unknown:
        sys.exit('statuses this script doesn\'t count: %s' % unknown)

    # every file, checked
    uploads, problems, seen = [], [], {}
    for i in items:
        for key, local, size, digest in files_of(base_run if i['id'] in held else run, i):
            if not local:
                problems.append('%s: no file on disk for %s' % (i['id'], key))
                continue
            if not digest or key.split('/')[-2] != digest[:12]:
                problems.append('%s: %s doesn\'t carry its SHA-256' % (i['id'], key))
                continue
            if key in seen:
                continue
            if size is not None and os.path.getsize(local) != size:
                problems.append('%s: %s is %d bytes, not %d' % (i['id'], local, os.path.getsize(local), size))
                continue
            got = sha256(local)
            if got != digest:
                problems.append('%s: %s has SHA-256 %s, not %s' % (i['id'], local, got[:12], digest[:12]))
                continue
            seen[key] = local
            uploads.append((key, local, digest, i['id']))
    if problems:
        print('\n'.join(problems[:40]))
        sys.exit('%d problems; nothing written' % len(problems))

    # the publish folder
    name = os.path.basename(run.rstrip('/'))
    out = os.path.join(ROOT, 'generated', 'publish', name)
    stage = os.path.join(out, 'files')
    os.makedirs(os.path.join(out, 'archive'), exist_ok=True)
    for key, local, _, _ in uploads:
        link = os.path.join(stage, key)
        os.makedirs(os.path.dirname(link), exist_ok=True)
        if os.path.islink(link):
            os.unlink(link)
        os.symlink(local, link)
    for i in gone:  # an earlier publish's links to a withdrawn item's files
        for key, _, _, _ in files_of(run, i):
            link = os.path.join(stage, key)
            if os.path.islink(link):
                os.unlink(link)
    if held:
        reasons = []
        if args.hold_note:
            reasons.append('ported, but a sprite sheet still needs reading (%s)' % ' / '.join(args.hold_note))
        if hold_ids:
            reasons.append(args.hold_why)
        index['held_back'] = {'ids': held, 'why': '; '.join(reasons)}
    by_status, by_game = {}, {}
    for i in items:
        by_status[i['status']] = by_status.get(i['status'], 0) + 1
        g = by_game.setdefault(i['game'], {})
        g[i['status']] = g.get(i['status'], 0) + 1
    index['summary']['by_status'] = dict(sorted(by_status.items()))
    index['summary']['by_game'] = {g: dict(sorted(c.items())) for g, c in sorted(by_game.items())}
    updated = datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')
    # the converter's own porting.json words each failure for people; use its words where it has them
    whys = {}
    if os.path.isfile(os.path.join(run, 'porting.json')):
        whys = {f['file']: f['why'] for f in json.load(open(os.path.join(run, 'porting.json'))).get('failed', [])}
    lists = {
        'index.json': json.dumps(index, ensure_ascii=False, indent=1) + '\n',
        'ids.txt': ''.join(i['id'] + '\n' for i in items),
        'sha256.txt': ''.join('%s %s\n' % (d, iid) for _, _, d, iid in uploads),
        'porting.json': json.dumps(porting(items, updated, whys), ensure_ascii=False, indent=1) + '\n',
    }
    for fname, text in lists.items():
        with open(os.path.join(out, 'archive', fname), 'w') as f:
            f.write(text)
    size = sum(os.path.getsize(l) for _, l, _, _ in uploads)
    print('%d items (%s); %d files, %.1f MB, all checked; %d held back; %d withdrawn' % (
        len(items), ', '.join('%s %d' % kv for kv in sorted(by_status.items())), len(uploads), size / 1e6, len(held),
        len(withdraw)))
    print('written to', out)
    if not args.upload:
        return

    # files first, then the lists, then index.json: a published list never names a missing file
    run_cmd(['rclone', 'copy', stage, REMOTE, '--copy-links', '--size-only', '--s3-no-check-bucket',
             '--header-upload', FOREVER, '--transfers', '16', '--checkers', '16', '--stats', '30s',
             '--stats-one-line'])
    for fname in ('ids.txt', 'sha256.txt', 'porting.json', 'index.json'):
        run_cmd(['rclone', 'copyto', os.path.join(out, 'archive', fname), '%s/archive/%s' % (REMOTE, fname),
                 '--s3-no-check-bucket', '--header-upload', FRESH])
    if args.r2_only:
        print('DreamHost skipped (--r2-only)')
        return
    run_cmd(['ssh', SSH_HOST, 'mkdir -p ' + SITE_DIR])
    run_cmd(['scp', '-q', os.path.join(out, 'archive', 'index.json'), '%s:%s/index.json' % (SSH_HOST, SITE_DIR)])


if __name__ == '__main__':
    main()
