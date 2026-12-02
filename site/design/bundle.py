#!/usr/bin/env python3
"""Make an upload-ready copy of the evedit.net mockups, for a web host such as DreamHost.

The mockups load their fonts from third_party/fonts and their sprites from generated/site-art, by
paths into this repository. This copies everything into one folder that works on its own:

    generated/site-upload/
        index.html archive.html item.html library-doc.html docs.html ids.html submit.html key.html
        site.css site.js keys.js archive.js ref.js
        fonts/   the open fonts and their licences
        art/     the game's sprites, the TCs' scenes and their Sillycon font (run extract_art.py first)
        art/pics/  the sample items' own pictures (<id>-<sha256 first 12>.png) and pictures.js
        art/ref/   the resource reference and each base game's default IDs (run extract_ref.py first)
        .htaccess, robots.txt   keep the preview out of search engines

generated/ is gitignored, so the game's art still never enters git.

    python3 site/design/extract_art.py
    python3 site/design/extract_ref.py
    python3 site/design/bundle.py
"""
import glob
import hashlib
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
MOCKUP = os.path.join(HERE, 'mockup')
FONTS = os.path.join(ROOT, 'third_party', 'fonts')
ART = os.path.join(ROOT, 'generated', 'site-art')
OUT = os.path.join(ROOT, 'generated', 'site-upload')

FONT_FILES = ['DejaVuSans.ttf', 'DejaVuSans-Bold.ttf', 'DejaVuSansCondensed-Bold.ttf', 'DejaVuSansMono.ttf',
              'Tinos-Regular.ttf', 'Tinos-Bold.ttf', 'DejaVu-LICENSE.txt', 'Tinos-OFL.txt']
REWRITES = [('../../../third_party/fonts/', 'fonts/'), ('../../../generated/site-art/', 'art/')]

HTACCESS = """# A preview of the evedit.net design, with sample data: keep it out of search engines.
# Delete these two blocks (and robots.txt) when the real site goes up.
<IfModule mod_headers.c>
  Header set X-Robots-Tag "noindex, nofollow"
</IfModule>

AddType font/ttf .ttf
AddDefaultCharset utf-8
AddCharset utf-8 .css .js

<IfModule mod_expires.c>
  ExpiresActive On
  ExpiresByType image/png "access plus 30 days"
  ExpiresByType font/ttf "access plus 1 year"
</IfModule>

<IfModule mod_headers.c>
  <FilesMatch "\\.(html|css|js|json)$">
    Header set Cache-Control "no-cache"
  </FilesMatch>
</IfModule>

# archive/index.json is 3.3 MB; compressed, about a fifth of that
<IfModule mod_deflate.c>
  AddOutputFilterByType DEFLATE application/json
</IfModule>
"""
ROBOTS = "User-agent: *\nDisallow: /\n"
# Pages, the stylesheet, the scripts and index.json are checked with the host on every visit, and
# each page asks for site.css and its scripts by their content (site.css?v=<hash>), so a browser can
# never pair a new page with an old stylesheet or script it kept from an earlier upload.
VERSIONED = ['site.css', 'site.js', 'keys.js', 'archive.js', 'ref.js']


def main():
    art = sorted(glob.glob(os.path.join(ART, 'ship-*.png')) + glob.glob(os.path.join(ART, 'planet-*.png'))
                 + glob.glob(os.path.join(ART, 'station-*.png')) + glob.glob(os.path.join(ART, 'scene-*.png'))
                 + glob.glob(os.path.join(ART, 'Sillycon.ttf')))
    if not art:
        sys.exit('No sprites in generated/site-art. Run: python3 site/design/extract_art.py')
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    os.makedirs(os.path.join(OUT, 'fonts'))
    os.makedirs(os.path.join(OUT, 'art', 'pics'))
    stamp = {}
    for name in VERSIONED:
        with open(os.path.join(MOCKUP, name), 'rb') as f:
            stamp[name] = hashlib.sha256(f.read()).hexdigest()[:10]
    for path in sorted(glob.glob(os.path.join(MOCKUP, '*'))):
        name = os.path.basename(path)
        with open(path, encoding='utf-8') as f:
            text = f.read()
        for old, new in REWRITES:
            text = text.replace(old, new)
        if name.endswith('.html'):
            for v in VERSIONED:
                for attr in ('href', 'src'):
                    text = text.replace('%s="%s"' % (attr, v), '%s="%s?v=%s"' % (attr, v, stamp[v]))
        if '../../../' in text:
            sys.exit('%s still points outside its folder' % name)
        with open(os.path.join(OUT, name), 'w', encoding='utf-8') as f:
            f.write(text)
    for name in FONT_FILES:
        shutil.copy2(os.path.join(FONTS, name), os.path.join(OUT, 'fonts', name))
    for path in art:
        shutil.copy2(path, os.path.join(OUT, 'art', os.path.basename(path)))
    # Plug-ins' own pictures load from the site itself, not from R2 (spec: "Each plug-in's own picture").
    for path in sorted(glob.glob(os.path.join(ART, 'pics', '*.png')) + glob.glob(os.path.join(ART, 'pics', 'pictures.js'))):
        shutil.copy2(path, os.path.join(OUT, 'art', 'pics', os.path.basename(path)))
    # The home page's banner: each game's planets, moons and stations, and eras.json (extract_art.py)
    era = sorted(glob.glob(os.path.join(ART, 'era', '*.png')) + glob.glob(os.path.join(ART, 'era', 'eras.json')))
    if not any(p.endswith('eras.json') for p in era):
        sys.exit('No banner art in generated/site-art/era. Run: python3 site/design/extract_art.py')
    os.makedirs(os.path.join(OUT, 'art', 'era'))
    for path in era:
        shutil.copy2(path, os.path.join(OUT, 'art', 'era', os.path.basename(path)))
    # The resource reference and default-ID tables (extract_ref.py), read from the game's data like the sprites
    refs = sorted(glob.glob(os.path.join(ART, 'ref', '*.json')))
    if not refs:
        sys.exit('No reference data in generated/site-art/ref. Run: python3 site/design/extract_ref.py')
    os.makedirs(os.path.join(OUT, 'art', 'ref'))
    for path in refs:
        shutil.copy2(path, os.path.join(OUT, 'art', 'ref', os.path.basename(path)))
    with open(os.path.join(OUT, '.htaccess'), 'w') as f:
        f.write(HTACCESS)
    with open(os.path.join(OUT, 'robots.txt'), 'w') as f:
        f.write(ROBOTS)
    total = sum(os.path.getsize(os.path.join(d, n)) for d, _, ns in os.walk(OUT) for n in ns)
    count = sum(len(ns) for _, _, ns in os.walk(OUT))
    print('%d files, %.1f MB, in %s' % (count, total / 1e6, OUT))


if __name__ == '__main__':
    main()
