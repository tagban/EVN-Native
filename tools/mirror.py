#!/usr/bin/env python3
"""Mirror the game and its TCs on Cloudflare R2, so the launcher can still get them when
download.escape-velocity.games is down.

The files go up unchanged, byte for byte. Each address includes the start of the file's SHA-256, so
an address always serves the same bytes: a new release gets a new address, and a launcher holding an
older mirror.json still finds the file that list expects.

    https://files.evedit.net/mirror/<id>/<first 12 hex digits of the SHA-256>/<original file name>

    mirror/ev-nova-ce/cc6a126de619/EV_Nova_Community_Edition.zip
    mirror/ev-override-for-nova/3711e120e84b/EV_Override_for_Nova.zip
    mirror/ev-classic-for-nova/e827e2a0a5d0/EV_Classic_for_Nova.zip

mirror.json lists them: each file's id, name, kind (game or tc), size, SHA-256, and its addresses in
the order to try them (the original site first, then this mirror). It goes up to two places, so
either host is enough:

    https://evedit.net/archive/mirror.json         (DreamHost, beside index.json)
    https://files.evedit.net/mirror/mirror.json    (R2)

The files go up first and mirror.json last, so a published list never names a file that isn't there.
The rest of the bucket holds the archive the same way: archive/<game>/<item id>/<sha256[:12]>/<name>,
each item's file and its original side by side (site/design/spec.md, "Where the files live").

    python3 tools/mirror.py           check the local copies against the original site, write
                                      generated/mirror/mirror.json, list what --upload would send
    python3 tools/mirror.py --upload  send the files and mirror.json to R2, then mirror.json to
                                      DreamHost (ssh host "evedit" in ~/.ssh/config); add --r2-only
                                      to leave DreamHost for later
    python3 tools/mirror.py --verify  download each file from the mirror and check its SHA-256,
                                      and check both published copies of mirror.json

--upload needs rclone and a remote for the bucket. The owner sets that up with their own Cloudflare
R2 API token; nothing here stores a key:

    brew install rclone
    rclone config     (new remote "evedit", storage "s3", provider "Cloudflare", region "auto",
                       the endpoint Cloudflare shows with the token)
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import urllib.request
from datetime import datetime, timezone

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
OUT = os.path.join(ROOT, 'generated', 'mirror')

PRIMARY = 'https://download.escape-velocity.games/'
FILES_URL = 'https://files.evedit.net/'
SITE_URL = 'https://evedit.net/archive/mirror.json'
REMOTE = 'evedit:evedit'  # rclone remote 'evedit', bucket 'evedit'
SSH_HOST = 'evedit'
SITE_DIR = 'evedit.net/archive'

# id, name, kind, local copy (from the repository root), address on the original site
SOURCES = [
    ('ev-nova-ce', 'EV Nova Community Edition', 'game',
     'inputs/ce-full/EV_Nova_Community_Edition.zip', PRIMARY + 'EV_Nova_Community_Edition.zip'),
    ('ev-override-for-nova', 'EV Override for Nova', 'tc',
     'inputs/tcs/evo-dl/EV_Override_for_Nova.zip', PRIMARY + 'EV_Override_for_Nova.zip'),
    ('ev-classic-for-nova', 'EV Classic for Nova', 'tc',
     'inputs/tcs/ev-classic-dl/EV_Classic_for_Nova.zip', PRIMARY + 'EV_Classic_for_Nova.zip'),
]

FOREVER = 'Cache-Control: public, max-age=31536000, immutable'
FRESH = 'Cache-Control: no-cache'
AGENT = {'User-Agent': 'evn-native-mirror/1'}


def sha256_of(stream):
    h = hashlib.sha256()
    for block in iter(lambda: stream.read(1 << 20), b''):
        h.update(block)
    return h.hexdigest()


def primary_size(url):
    """The size the original site gives, or None when it can't be reached."""
    try:
        req = urllib.request.Request(url, method='HEAD', headers=AGENT)
        with urllib.request.urlopen(req, timeout=20) as r:
            return int(r.headers['Content-Length'])
    except Exception as e:
        print('  (could not reach %s: %s; going by the local copy)' % (url, e))
        return None


def build(files_url):
    entries, uploads = [], []
    for ident, name, kind, rel, primary in SOURCES:
        path = os.path.join(ROOT, rel)
        if not os.path.isfile(path):
            sys.exit('Missing %s. Download it from %s' % (rel, primary))
        size = os.path.getsize(path)
        with open(path, 'rb') as f:
            digest = sha256_of(f)
        online = primary_size(primary)
        if online is not None and online != size:
            sys.exit('%s is %d bytes here but %d on %s: download it again first.' % (rel, size, online, primary))
        key = 'mirror/%s/%s/%s' % (ident, digest[:12], os.path.basename(path))
        entries.append({'id': ident, 'name': name, 'kind': kind, 'file': os.path.basename(path),
                        'size': size, 'sha256': digest, 'urls': [primary, files_url + key]})
        uploads.append((path, key))
    return entries, uploads


def write_manifest(entries):
    os.makedirs(OUT, exist_ok=True)
    out = os.path.join(OUT, 'mirror.json')
    updated = datetime.now(timezone.utc).strftime('%Y-%m-%d')
    try:  # keep the old date when nothing changed, so an unchanged list stays byte-identical
        with open(out, encoding='utf-8') as f:
            old = json.load(f)
        if old.get('files') == entries:
            updated = old.get('updated', updated)
    except (OSError, ValueError):
        pass
    manifest = {'format': 1, 'updated': updated, 'files': entries}
    with open(out, 'w', encoding='utf-8') as f:
        json.dump(manifest, f, indent=2, ensure_ascii=False)
        f.write('\n')
    return out


def run(cmd):
    print('  $ ' + ' '.join(cmd))
    subprocess.run(cmd, check=True)


def upload(uploads, manifest, remote, ssh_host, site=True):
    if not shutil.which('rclone'):
        sys.exit('rclone is not installed. Run: brew install rclone, then rclone config (see the top of this file).')
    remotes = subprocess.run(['rclone', 'listremotes'], capture_output=True, text=True).stdout.split()
    if remote.split(':')[0] + ':' not in remotes:
        sys.exit('rclone has no remote "%s". Set it up with: rclone config' % remote.split(':')[0])
    for path, key in uploads:
        run(['rclone', 'copyto', path, '%s/%s' % (remote, key), '--s3-no-check-bucket',
             '--header-upload', FOREVER])
    run(['rclone', 'copyto', manifest, '%s/mirror/mirror.json' % remote, '--s3-no-check-bucket',
         '--header-upload', FRESH])
    if not site:
        print('DreamHost skipped (--r2-only): run --upload again once ssh %s works' % ssh_host)
        return
    run(['ssh', ssh_host, 'mkdir -p ' + SITE_DIR])
    run(['scp', '-q', manifest, '%s:%s/mirror.json' % (ssh_host, SITE_DIR)])


def verify(entries, manifest, files_url, site=True):
    bad = 0
    for e in entries:
        url = e['urls'][-1]
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=60) as r:
                ok = sha256_of(r) == e['sha256']
        except Exception as err:
            print('  FAIL %s: %s' % (url, err))
            bad += 1
            continue
        print('  %s %s' % ('ok  ' if ok else 'FAIL', url))
        bad += not ok
    with open(manifest, 'rb') as f:
        local = f.read()
    for url in ((SITE_URL,) if site else ()) + (files_url + 'mirror/mirror.json',):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=20) as r:
                ok = r.read() == local
        except Exception as err:
            print('  FAIL %s: %s' % (url, err))
            bad += 1
            continue
        print('  %s %s%s' % ('ok  ' if ok else 'FAIL', url, '' if ok else ' (differs from the local mirror.json)'))
        bad += not ok
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--upload', action='store_true', help='send the files and mirror.json to R2 and DreamHost')
    ap.add_argument('--r2-only', action='store_true', help='leave out the copy of mirror.json on DreamHost (with --upload or --verify)')
    ap.add_argument('--verify', action='store_true', help='download from the mirror and check every SHA-256')
    ap.add_argument('--remote', default=REMOTE, help='rclone remote and bucket (default %(default)s)')
    ap.add_argument('--files-url', default=FILES_URL, help='the bucket\'s public address (default %(default)s)')
    ap.add_argument('--ssh-host', default=SSH_HOST, help='ssh host for DreamHost (default %(default)s)')
    args = ap.parse_args()
    files_url = args.files_url.rstrip('/') + '/'

    entries, uploads = build(files_url)
    manifest = write_manifest(entries)
    for e in entries:
        print('%-22s %11s bytes  %s' % (e['id'], format(e['size'], ','), e['urls'][-1]))
    print('wrote %s' % os.path.relpath(manifest, ROOT))

    if args.upload:
        upload(uploads, manifest, args.remote, args.ssh_host, site=not args.r2_only)
    elif not args.verify:
        print('nothing sent; --upload sends %d files and mirror.json to %s, and mirror.json to %s:%s/'
              % (len(uploads), args.remote, args.ssh_host, SITE_DIR))
    if args.verify:
        sys.exit(1 if verify(entries, manifest, files_url, site=not args.r2_only) else 0)


if __name__ == '__main__':
    main()
