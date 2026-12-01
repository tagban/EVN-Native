# evedit.net: design

The site should feel like landing at a spaceport in EV Nova. Each section is one of the game's own screens:

| Section | Nova screen it borrows from | What it holds |
| --- | --- | --- |
| Home | the spaceport: a view of space, its description, buttons down the side | what EVN-Native is, news, launcher downloads, progress, thanks |
| Archive | the outfitter: a grid of items, the selected one described beside it | the converted add-on archive, by game and category |
| An archive item | the shipyard: the ship turning, its spec readout, Buy | one plug-in, TC, cheat, guide or utility |
| Library | the mission BBS: a list on the left, the text beside it | preserved documents as readable pages |
| Docs | the same reader as the library | `plugin-format.md`, `plugin-types-nova.md` |
| EV Edit | later | downloads, then perhaps the editor in the browser |

Mockups: [mockup/](mockup/) (`index.html`, `archive.html`, `item.html`, `library-doc.html`), with
`site.css` as the design system and `site.js` for the starfield, sprites and Captain Hector.

The section is called **Archive**, not Store, because nothing on the site costs anything (decided
2026-11-30). The launcher's tab uses the same name.

## Art

- **The game's own sprites, everywhere:** ships, planets and stations from EV Nova's data, as the
  owner decided on 2026-11-30. Ships turn, using their rotation frames (frame 0 points north, then
  clockwise; most ships have 36 frames, big ones 64).
- **Never in git.** [extract_art.py](extract_art.py) decodes the sprites (`rlëD`) from the
  player's own `Nova Files` into `generated/site-art/` (gitignored). The site's build will do the
  same from CE's download. All game art sits in one folder, so it can be swapped out if anyone asks.
- **No logos.** Not the EV Nova wordmark, not the ATMOS or Ambrosia logos, and no copy of
  Ambrosia's site. The site's own mark is a plain diamond and the word EVEDIT.
- **Rights.** Ambrosia closed over ten years ago, but the art still belongs to someone. Matt Burch,
  who wrote EV, has let community projects do this and freed the registration tool. A one-line OK
  from him for EVN-Native would settle the plan's "permission in writing" item.
- **Plug-in thumbnails** come from each plug-in's own graphics: the converter renders its first new
  ship's sprite, or its shipyard picture. Plug-ins with no graphics (cheats, fixes) get a game sprite
  chosen by category. Guides get a page icon, utilities a screen icon.

## Colour

Taken from Nova's interface resources (`cölr` 128 and the status-bar schemes in `ïntf` 128-134),
read from CE's data on 2026-11-30.

| Token | Value | From | Used for |
| --- | --- | --- | --- |
| `--space` | `#000000` | List Background | every page |
| `--text` | `#ffffff` | List Text, Button Up | text, button labels |
| `--text-dim` | `#888888` | `ïntf` Dim Text | secondary text |
| `--pressed` | `#808080` | Button Down | pressed buttons |
| `--disabled` | `#262626` | Button Disabled | disabled buttons |
| `--grid` | `#404040` | Grid Dim, Progress Outline | grid lines, field borders |
| `--red` | `#ff0000` | Menu Bright, Grid Bright | Nova's accent, selection |
| `--red-dim` | `#800000` | Menu Dim, List Highlight | list highlight, red buttons |
| metal | `#c4c4cb` → `#1a1a1e` | | panel frames (a bevelled gradient) |

**One accent per game**, as Nova's status bar changes colour by faction. The accent colours the
selection frame, tab underline, list highlight and chips:

| Game | Accent | Dim | From |
| --- | --- | --- | --- |
| EV Nova | `#ff0000` | `#800000` | `ïntf` 128 |
| EV Override | `#19ff19` | `#009900` | `ïntf` 131 |
| Escape Velocity | `#3da5ff` | `#1d4f7a` | `ïntf` 134 |
| Other TCs | `#d17ac9` | `#5e3659` | `ïntf` 129 |

**Status** always shows its word, never colour alone:

| Status | Mark | For | Meaning |
| --- | --- | --- | --- |
| Tested | white dot | plug-ins, cheats, TCs | it loads, and someone has played it |
| Converted | grey dot | plug-ins, cheats, TCs | only the format changed; it loads |
| Ported | amber ring | EV and EVO plug-ins | moved onto the Nova engine; nobody has played it yet |
| Web page | grey dot | guides | readable in the library; original kept |
| As is | grey dot | utilities, misc | kept as downloaded, for history |
| Missing | ✕, greyed tile | anything | the saved original is broken or empty; it's still offered if it holds anything |

## Type

Open fonts only, the ones the engine already bundles (`third_party/fonts`), served from the site:

| Role | Font | Stands in for | Where |
| --- | --- | --- | --- |
| Headings, buttons, labels | DejaVu Sans Condensed Bold, capitals, spaced 0.04-0.1em | Charcoal, Nova's button font | everything that's a control or a title |
| Interface text | DejaVu Sans, 14 px / 1.55 | Geneva, Nova's text font | body, lists, readouts |
| Reading | Tinos, 18 px / 1.65 (17 on phones) | Times | library and docs pages |
| Code, hashes, file names | DejaVu Sans Mono, 12-13 px | Monaco | resource types, SHA-256, file names |

For the web, subset them to Latin plus the accented letters Nova's type codes use (ï ë ö ü ÿ ä ç),
as WOFF2.

## Components

All in [mockup/site.css](mockup/site.css).

| Component | Class | Looks like | Notes |
| --- | --- | --- | --- |
| Frame | `.frame > .in` | Nova's bevelled metal dialog, corners cut | `.thin` for small panels |
| Plate | `.plate` | the dialog's title strip, with a lit LED | title, then an optional dim note or button |
| Button | `.btn` | a metal-rimmed capsule, white Charcoal capitals | `.red` for the one main action on a page, `.block` full width, `.big`; pressed text goes grey, disabled goes dark |
| Chip | `.chip`, `.chip.game` | a small black label | game, category, TC |
| Status | `.status.<name>` | a dot and a word | see above |
| Tile | `.tile` | an outfitter grid cell: sprite on black, name, status, size | grid lines `#404040`; selected gets a 2 px accent frame and glow; missing is greyed |
| List | `.list` | the mission BBS list | selected row in the accent's dim colour |
| Bars | `.bar` | the status bar's shield, armour and fuel | archive progress, milestones, a plug-in's changes |
| Readout | `.readout` | the shipyard's spec sheet | label in small capitals, value beside it |
| Viewport | `.viewport` | a window onto space | holds sprites; a few fixed stars |
| Sprite | `.spr`, `data-ship`, `data-f` | one ship, at a heading or turning | `data-f` is a heading in degrees; `.spin` turns it, stopped for reduced motion |
| Console | `.console` | the top strip, with a red line under it | logo, sections, search, Get the launcher |
| Hail | `.hail` | Nova's comm dialog | Captain Hector, below |

The page background is a starfield on a canvas: three layers drifting slowly left, as in flight. It
stays still for anyone who asks for reduced motion.

## Layout

- Content up to 1240 px wide, with 24 px gutters (16 px on phones).
- **Desktop (over 1180 px):** the archive has three columns (filters 232 px, grid, detail 330 px).
  The item page is the turning ship beside a 400 px info panel, then the text beside a 380 px
  readout. The library is contents (240 px), text, and document details (280 px).
- **Tablet (900 to 1180 px):** the archive's detail panel goes, and a tile opens the item page.
  The library's side panels move below.
- **Phone (up to 900 px):** one column.
  - The header becomes the mark and a Menu button, which opens the sections as stacked buttons.
  - The spaceport buttons go under the text.
  - The archive's game tabs scroll sideways, its filters sit behind a Filters button, and the grid
    is two tiles wide.
  - The library's contents sit behind a Contents button.
  - Every page was checked at 390 px with no sideways scroll.

## How the archive's data shows

From `index.json` (fields sketched in [plugin-format.md](../../docs/plugin-format.md) section 6 and
the plan). The saved Ambrosia index pages add the date, rating, votes and download count.

| `index.json` field | Where it shows |
| --- | --- |
| `name`, `version` | tile, item title |
| `game` | tab, accent colour, game chip, extension on the download button (`.evn`, `.evo`, `.ev`) |
| `category` | category list, chip, breadcrumbs. Categories are the owner's folders: Plug-ins, Cheats, Guides, Utilities, and Misc for Nova |
| `tc` (true for total conversions) | a TC chip, the TCs-only filter, the Other TCs tab |
| `author` | under the title. Ambrosia's index often says *Anonymous* while the real name is in the description or readme, so the converter should fill this in from the readme, and keep where it came from |
| `description` | the detail panel (shortened), the item page (whole) |
| `status` | status word and its explanation |
| `file`, `size`, `sha256`, `path` | the main download button (ours), readout. `path` is its address under `files.evedit.net` |
| `source.file`, `source.size`, `source.sha256`, `source.path` | the Original file button, with its format and size; readout. No `source.path` means there's nothing to offer |
| `source.ambrosia_id` | readout |
| `converted.from`, `converted.by` | readout |
| `ambrosia.date`, `.rating`, `.votes`, `.downloads` | readout ("Downloads then", "Rating then"); the default sort |
| `needs` (other files it needs, e.g. Polycon's graphics) | a line in amber, linked |
| `files` (from `plugin.json`) | What's inside, in load order |
| `changes`: resources added, replaced, and which plug-ins overlap | Changes to the game; from each `.rez` resource map |
| `thumb`, `screenshots` | tile, item page; rendered by the converter |

Each game's tab opens with what it needs to play: EV Override's and EV's tabs link to *EV Override
for Nova* and *EV Classic for Nova*.

## Two files per item

The owner asked for this on 2026-12-01. Each item's page offers both its file and the original:

- **Ours** (`.evn`, `.evo`, `.ev`) is the main download. It's the only one the launcher's Archive and
  the in-game plug-in list show.
- **The original** is offered byte for byte as Ambrosia served it (`.sit.hqx`, `.sit`, `.bin`,
  `.zip`...), for people on old Macs and PCs. Only the website offers it, on the item page and in
  the archive's detail panel. It appears under ours as "Original file", with its format and size.
  The format comes from the file's extension, or from its contents when it has none (one EVO file is
  MacBinary with no extension, so it shows as `.bin`). The download keeps Ambrosia's file name.
- **Guides and utilities** usually have no file of ours. For utilities, the original is the only
  download. Guides are read in the library, and their original sits beside it.
- **Guides and utilities that hold game data** do get ours too (the owner decided on 2026-12-01).
  Game data means any of Nova's 23 data types, the `TYPES` in
  [tools/nova_types.py](../../tools/nova_types.py), such as `chär`, `shïp`, `spöb`, `sÿst`, `cölr`,
  `shän` and `spïn`. A tool's own interface (`DITL`, `DLOG`, `MENU`), editor templates (`TMPL`) and
  bare pictures don't count.
  - In Nova's collection, 10 qualify: Char Pick, EV-Nova Guide, redhypergate, WinNova Resolution
    Patcher, AbsoluteMinimum, AddShips, PaintOutfitTutorial, SAE Development Package, ShpBits and
    TutorialsInS.
  - SpacePort (2257) has a few `bööm` resources, but they belong to the porting tool itself, so it
    stays original-only.
  - These items keep their category, and the launcher's Archive lists them with it.
- **Missing items** still offer their original when it holds anything. For example, a StuffIt
  archive our converter can't open may still open on an old Mac. The original isn't offered when
  there's nothing in it. The 2026-12-01 survey of the owner's archive found three kinds:
  - empty files (19)
  - stand-ins saved in the file's place: eight-byte files reading "EV-Edit", left when a Mac file
    lost its resource fork (6), and ARPIA2's 83-byte redirect page (1)
  - zips holding only empty files, like Dësc Fixer's
  The converter decides which originals are offered, and says so by leaving out `source.path`.
- **An original that's a folder rather than one file** is offered as a zip we make. That's the
  case for the 3 Colosseum items, which have no Ambrosia number. The zip is stored, not
  compressed, so every file inside is byte for byte what's in the folder. `.DS_Store` is left out.
  Their files are already MacBinary, RTF, PNG and MP3, so nothing is lost. The zip has its files in
  sorted order with their own dates in UTC, so building it twice, on any machine, gives the same
  SHA-256. `source.zipped`
  is true for these, and the button says "Original files, zipped here" instead of claiming
  Ambrosia's bytes.

## Where the files live

The site, `index.json` and `mirror.json` are on DreamHost. The downloads are on Cloudflare R2, at
`files.evedit.net`, which has no download fees. Every file's address includes the start of its
SHA-256, so an address always serves the same bytes. A new version gets a new address, and old
copies of `index.json` keep working.

| Address under `files.evedit.net` | What |
| --- | --- |
| `archive/<game>/<item id>/<first 12 hex digits of SHA-256>/<file name>` | each item's file and its original, side by side; `<game>` is `evn`, `evo` or `ev`, and `<item id>` is the item's `id` (below) |
| `mirror/<id>/<first 12 hex digits of SHA-256>/<file name>` | the game and TCs, as on download.escape-velocity.games, for when that site is down ([tools/mirror.py](../../tools/mirror.py)) |
| `mirror/mirror.json` | the list of those, also at `evedit.net/archive/mirror.json` |

- **An item's `id`** is a string, and it never changes once the item is posted:
  - its Ambrosia add-on number, as digits (`"1891"`)
  - for an item with no number, a slug of its name: lowercase ASCII letters and digits, with each run
    of anything else turned into one `-` (`"red-cube"`, `"colosseum-1-2-part-1"`). A slug must
    have a letter in it, so it can't clash with a number: a name with no letters gets `item-` in
    front. If two items' slugs match, the later one gets `-2`.
  - Items published from EV Edit later get slugs the same way.
  - The 2026-12-01 conversion found 10 items with no number: 7 in Nova's Misc folder and the 3
    Colosseum folders.
- In addresses, each character other than ASCII letters, digits, `.`, `-` and `_` becomes one `_`
  (`Dësc` becomes `D_sc`). The download is still saved under the real name.
- Files are cached for a year, because an address never changes its bytes. `index.json` and
  `mirror.json` are checked on every fetch.
- **Size,** measured on 2026-12-01: the originals come to 1.71 GB in 2,020 files. That's 1.40 GB
  of plug-ins, 213 MB of utilities, 45 MB of cheats, 43 MB of guides and 2 MB of misc. Our files
  should come to about the size of the originals they're made from (1.45 GB), so the bucket should
  stay around 3-4 GB, under R2's free 10 GB.

**Old e-mail addresses.** Many 2002-2008 descriptions end with the author's address. Suggest
hiding them on the page (they stay in the readme inside the download).

## Captain Hector

The shareware ship in the exe is "Captain Hector, Shareware Enforcer". Here he's retired, and he
drops by to remember the good times and to thank the people who made the games, never to sell.

- **How often:** at most once a week, on about a third of visits, after 25 seconds on a page. The
  first visit is never interrupted.
- **What happens:** his ship flies in from the upper right, turns to face you, and a hail opens in
  the corner (above the bottom edge on phones). It never blocks the page. *Thanks, Hector* sends
  him off; *All credits* goes to the thanks list on the home page.
- **What he says:** one thank-you per visit, taken in turn from a data file (`hector.json`), so names
  can be added without code. It starts with Matt Burch, Andrew Welch, ATMOS, andrews05 and
  FunkyFr3sh, and the plug-in makers.
- **Reduced motion:** no flight; the hail just appears.
- **His ship:** the mockup uses the Thunderhead. Which ship the game gives him hasn't been checked.
- The mockup only hails on request: add `?hector` to a page, or press *Hail Captain Hector* on the
  home page.

## Accessibility

- White on black for text, `#888` for secondary text (5.9:1 on black). Status and game are always
  named in words.
- Every control works from the keyboard. Focus shows as an accent outline.
- Motion (starfield, turning ships, flights, the pulsing bar) stops under `prefers-reduced-motion`.
- Sprites are decoration (`aria-hidden` or empty `alt`), except the item page's ship, which is
  labelled.

## Later: publishing from EV Edit

The owner wants EV Edit to bring in sprites from other plug-ins, and to publish new versions of a
plug-in straight to the archive, under the author's nickname.

- **This is the site's one piece of server code:** an upload endpoint, for example a Cloudflare
  Worker writing to R2. The next site build then adds the new version to `index.json` on DreamHost.
  Everything else stays static.
- **Identity:** each EV Edit install makes a signing key. The nickname is tied to that key, and only
  that key can post new versions of a plug-in it published. A bare install ID could be copied.
- **On the item page:** "Published from EV Edit by <nickname>", a version history, and the date of
  each version.
- **Borrowed sprites:** EV Edit records where each imported sprite came from in `plugin.json`, and
  the item page credits it: "uses graphics from X by Y".
- **Checks before posting:** the same headless boot the converter uses, plus size limits.

## To decide

- The site generator. The site is about 2,000 item pages from `index.json`, plus Markdown docs and
  converted documents.
- The address for takedowns (the mockup says `takedown@evedit.net`).
- Hector's ship.

## Viewing the mockups

```bash
python3 site/design/extract_art.py
```

```bash
python3 -m http.server 8765 --bind 127.0.0.1
```

Then open <http://127.0.0.1:8765/site/design/mockup/index.html>. Serve from the repository root: the
pages load the fonts from `third_party/fonts` and the art from `generated/site-art`.
