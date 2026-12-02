# evedit.net: design

The site should feel like landing at a spaceport in EV Nova. Each section is one of the game's own screens:

| Section | Nova screen it borrows from | What it holds |
| --- | --- | --- |
| Home | the spaceport: a view of space, its description, buttons down the side | what EVN-Native is, news, launcher downloads, progress, thanks |
| Archive | the outfitter: a grid of items, the selected one described beside it | the converted add-on archive, by game and category |
| An archive item | the shipyard: the ship turning, its spec readout, Buy | one plug-in, TC, cheat, guide or utility |
| Library | the mission BBS: a list on the left, the text beside it | preserved documents as readable pages |
| Docs | the same reader as the library | every resource type of each game, and every default ID |
| EV Edit | a section of the home page, for now | its downloads, once released; then perhaps the editor in the browser |

Mockups: [mockup/](mockup/) (`index.html`, `archive.html`, `item.html`, `library-doc.html`), with
`site.css` as the design system and `site.js` for the starfield, sprites and Cap'n Hector.
`archive.js` reads the real archive for `archive.html`, `item.html` (`item.html?id=<id>`) and
`library-doc.html` (`library-doc.html?id=<id>`), so those pages show every item.

The home page's download buttons go to the launcher's latest release on GitHub: each button's file
(`EV-Nova-<version>-mac.zip`, `-windows-setup.exe`, `-linux.AppImage`, `-linux.deb`) is found by
the end of its name through GitHub's API, and without an answer the buttons go to
`https://github.com/tagban/EVN-Native/releases/latest`, so a new release needs no change to the
site. The release's version and date show as a chip in the section's title bar, linking to its notes.

**EV Edit** has its own section on the home page (`#evedit`), linked from every page's header,
menu and footer. Its downloads come the same way from `tagban/EVEdit-Native`'s newest release that
has them (`EVEdit-<version>-mac.zip`, `-windows-setup.exe`, `-linux.AppImage`, `-linux.deb`;
a pre-release counts, since early versions may be marked so). Until one exists the section says
it's coming and shows no button, so no link is ever broken.

**The banner** (the home page's view of space) shows a different game on each page load, in turn:
EV, then EV Override, then Nova, counted in the browser (`localStorage` `evn-era-n`; with no
storage, a game at random). Nothing pins a game to a tab: keeping one per tab (`sessionStorage`)
showed the same game on every reload. `?era=ev`, `evo` or `evn` picks one without moving the count.
Its label, bottom left, names the game and year, and a click shows the next on this page only. It
draws on a canvas with that game's own art, which `extract_art.py` writes to `generated/site-art/era/` with `eras.json`: a planet, a moon and a station
from Nova's data or the game's TC, its ships, and its beam weapons' colour, length and width read
from their `wëap`.
- Ships fly in and land as in the game, shrinking onto the planet or station; they wait, take off
  growing from it, and leave, and new ones (a different ship each time) take their places.
- Every 12 to 22 seconds a fighter chases another ship across, firing that game's beams.
- The planets turn slowly: the surface slides across the disc as on a globe, shaded as the sprite
  is, so a lit side stays lit.
- EV's and EVO's sprites are drawn at twice their size without smoothing, as the originals looked
  on a big screen.
- With reduced motion it's one still picture. The drawing pauses while the banner is off screen or
  the tab is hidden. Without the script, the old still picture (Nova's planet and station) shows.

The section is called **Archive**, not Store, because nothing on the site costs anything (decided
2026-11-30). The launcher's tab uses the same name.

## Art

- **The game's own sprites, everywhere:** ships, planets and stations from EV Nova's data, as the
  owner decided on 2026-11-30. Ships turn, using their rotation frames (frame 0 points north, then
  clockwise; most ships have 36 frames, big ones 64).
- **Never in git.** [extract_art.py](extract_art.py) decodes the sprites (`rlëD`) from the
  player's own `Nova Files` into `generated/site-art/` (gitignored). The site's build will do the
  same from CE's download. All game art sits in one folder, so it can be swapped out if anyone asks.
- **EV's and EVO's own art:** EV and EVO items never show Nova's ships. From the *EV Classic for
  Nova* and *EV Override for Nova* folders, the same script writes 12 of each game's ships
  (`ship-ev-<name>.png`, `ship-evo-<name>.png`: the Kestrel, the Confederate Cruiser, the Voinian
  Dreadnought, the UE Cruiser and others). These are the original games' sprites, so they're
  smaller and rougher than Nova's.
  - It also decodes each TC's PICT 8200 (a 640×480 scene: an ocean for EV, a docking hangar for
    EVO) and copies their font, Sillycon.
  - Their main menu (PICT 8000) and splash (131) are left alone, because those carry the logos.
  - Fallback thumbnails for EV and EVO items (cheats, fixes) come from these ships, not Nova's.
- **No logos.** Not the EV Nova wordmark, not the ATMOS or Ambrosia logos, and no copy of
  Ambrosia's site. The site's own mark is a plain diamond and the word EVEDIT.
- **Rights.** Ambrosia closed over ten years ago, but the art still belongs to someone. Matt Burch,
  who wrote EV, has let community projects do this and freed the registration tool. A one-line OK
  from him for EVN-Native would settle the plan's "permission in writing" item.
- **Each plug-in's own picture** (asked for 2026-12-01): the converter renders one picture from the
  plug-in's own graphics, such as a new ship's shipyard picture or sprite, into a small PNG. It
  goes on R2 and into `index.json`. The site shows it on the item's card, in the archive's detail
  panel and on the item page; see "Each plug-in's own picture" below. Items with no graphics of
  their own (cheats, fixes) keep the old look: a game sprite chosen by category (EV's or EVO's own
  for their items). Guides get a page icon, utilities a screen icon.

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

**One accent per game.** The accent colours the selection frame, tab underline, list highlight and
chips:

| Game | Accent | Dim | From |
| --- | --- | --- | --- |
| EV Nova | `#ff0000` | `#800000` | Nova's `cölr` 128 (Menu Bright, Menu Dim) |
| EV Override | `#f8c830` | `#986000` | the gold of EVO's own main menu (PICT 8000) |
| Escape Velocity | `#00ff00` | `#009900` | *EV Classic for Nova*'s `cölr` 128 |
| Other TCs | `#d17ac9` | `#5e3659` | Nova's `ïntf` 129 |

**Each game's own interface** (asked for 2026-12-01). On EV Override's and Escape Velocity's tabs,
and on their items' pages, the whole page wears that game's interface, not just the accent:

| Token | Nova | EV | EVO | From |
| --- | --- | --- | --- | --- |
| `--accent`, `--accent-dim` | `#ff0000`, `#800000` | `#00ff00`, `#009900` | `#f8c830`, `#986000` | Menu Bright, Menu Dim |
| `--prog`, `--prog-dim` | `#ff0000`, `#800000` | `#00ff00`, `#008400` | `#f8c830`, `#986000` | Progress Bright, Progress Dim |
| `--grid` | `#404040` | `#000044` | `#000044` | Grid Dim |
| `--text-dim` | `#888888` | `#009900` | `#c89830` | `ïntf` Dim Text |
| `--pressed` | `#808080` | `#00ff00` | `#f8c830` | Button Down |
| lit button (`.btn.red`) | red, down to `#800000` | green, down to `#008800` | gold, down to `#705000` | List Highlight |
| `--f-head` | Charcoal (stand-in) | Sillycon | Sillycon | Button Font |
| `--scene` | none | an ocean (PICT 8200) | a docking hangar (PICT 8200) | the Archive tab's banner |

- **EV is green and black,** as *EV Classic for Nova*'s `cölr` and `ïntf` give it.
- **EVO is gold.** *EV Override for Nova* reuses EV Classic's green `cölr` and `ïntf`, byte for
  byte. EV Override always had a lot of yellow (the owner, 2026-12-01), and its own art does too, so
  EVO's colours are sampled from the gold of its main menu instead. The grid and the font are the
  TCs' own.
- The All tab and Nova's pages keep Nova's look. Other TCs only change the accent.
- In the mockups, `.page[data-game]` sets the whole theme. A `data-game` on a single tile, chip or
  panel sets only the accent, so the All tab's grid isn't patchy.

**Status** always shows its word, never colour alone:

| Status | Mark | For | Meaning |
| --- | --- | --- | --- |
| Tested | white dot | plug-ins, cheats, TCs | it loads, and someone has played it |
| Converted | grey dot | plug-ins, cheats, TCs | only the format changed; it loads |
| Ported | amber ring | EV and EVO plug-ins | moved onto the Nova engine; nobody has played it yet |
| Web page | grey square | guides | in the library as its original file; a readable page later |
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

**Sillycon** is the one game font: the button and status-bar font that *EV Override for Nova* and
*EV Classic for Nova* ship and name in their `cölr` and `ïntf`. EV's and EVO's pages use it for
headings, buttons and labels. Its name table has no copyright or licence, so it's handled like the
game's art. `extract_art.py` copies it from the TC folder into `generated/site-art/`, and it never
enters git.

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
| Hail | `.hail` | Nova's comm dialog | Cap'n Hector, below |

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

- **Where the pages get it:** `evedit.net/archive/index.json`, else `files.evedit.net/archive/index.json`
  when DreamHost doesn't answer, then `added.json` from the service and `ratings.json` for "Rating
  now". Downloads and pictures load from `files.evedit.net`, at the items' paths. The Archive shows
  120 tiles at a time, with "Show more" for the next. On this computer, `?index=/path/to/index.json`
  reads a local copy.
- **Statuses** as `index.json` gives them, with the words the site uses: `tested` Tested,
  `converted` Converted, `ported` Ported, `needs-port` Porting (being moved onto Nova's engine, held
  back until it's ready), `page` Web page, `asis` As is, `not-a-plugin` Not a plug-in (a saved pilot
  or a program), `unsupported` Can't open (the converter can't open the original yet), and
  `missing` Missing.
- **The main download** is ours when the item has a `path`. Without one, the original is the main
  download (utilities, guides with no game data, and items not converted). EV Classic for Nova and
  EV Override for Nova have no `path` of ours, so their original zip is offered.
- **Names** drop a StuffIt, BinHex, MacBinary or zip extension Ambrosia's index left on them
  ("0 Mass Outfits.sit" shows as "0 Mass Outfits").

| `index.json` field | Where it shows |
| --- | --- |
| `name`, `version` | tile, item title |
| `game` | tab, accent colour (and, for EV and EVO, the whole page's theme), game chip, extension on the download button (`.evn`, `.evo`, `.ev`) |
| `category` | category list, chip, breadcrumbs. Categories are the owner's folders: Plug-ins, Cheats, Guides, Utilities, and Misc for Nova |
| `tc` (true for total conversions) | a TC chip, the TCs-only filter, the Other TCs tab |
| `author` | under the title. Ambrosia's index often says *Anonymous* while the real name is in the description or readme, so the converter should fill this in from the readme or description, and keep where it came from. The name links to `archive.html?by=<name>`, which shows that maker's add-ons |
| `description` | the detail panel (shortened), the item page (whole) |
| `status` | status word and its explanation |
| `file`, `size`, `sha256`, `path` | the main download button (ours), readout. `path` is its address under `files.evedit.net` |
| `source.file`, `source.size`, `source.sha256`, `source.path` | the Original file button, with its format and size; readout. No `source.path` means there's nothing to offer |
| `source.ambrosia_id` | readout |
| `source.kind`, `source.zipped` | the button's label: "Original file" for Ambrosia's own bytes, "Original files, zipped here" when `zipped` is true (a folder, or a plug-in in parts) |
| `source.parts` | for a plug-in Ambrosia had in parts: each part's number, name and size, listed under the button |
| `converted.from`, `converted.by` | readout |
| `ambrosia.date`, `.rating`, `.votes`, `.downloads` | readout ("Downloads then", "Rating then"); the default sort |
| `needs` (other files it needs, e.g. Polycon's graphics) | a line in amber, linked |
| `files` (from `plugin.json`) | What's inside, in load order |
| `changes`: resources added, replaced, and which plug-ins overlap | Changes to the game; from each `.rez` resource map |
| `picture`, `screenshots` | card, detail panel, item page; rendered by the converter. See below |

Each game's tab opens with what it needs to play: EV Override's and EV's tabs link to *EV Override
for Nova* and *EV Classic for Nova*.

### The library

`library-doc.html` holds the archive's Guides category (106 on 2026-12-01), as the mission BBS: the
contents on the left, the document beside them, its details on the right.

- **Contents:** by game (EV Nova, EV Override, Escape Velocity), each with its Bibles and references
  first (a name with Bible, Reference, templates or Developers Kit in it), then its guides, by name.
  A box above finds by name, description or author.
- **The document:** its description from Ambrosia's index, in the reading font, with a light-page
  switch. An original that's a PDF or a picture shows in the page; the rest are StuffIt, BinHex and
  the like, so the page says to download the original and what opens it. None is a readable web
  page yet: that waits for a converter that turns them into one.
- **Downloads** as on the item page: the original, and ours for the 6 guides that hold game data.
  "In the archive" opens the item page, and a guide's item page links back with "In the library".
- **Details:** its readout, "Rating now", and up to six others from its group, most downloaded first.
- **Addresses:** `?id=<id>` opens one, `?game=evn|evo|ev` that game's most downloaded reference;
  with neither, EV Nova's. Picking one doesn't reload the page, and the address follows.

### The docs: resource reference and default IDs

The Docs link opens `docs.html`, a reference for plug-in makers, and `ids.html`, every resource in
each base game. Both are in our own words and our own layouts; the Bibles stay in the library, linked
from every page, and none of their text is copied.

- **The notes.** Each resource type of each game is written up by hand in
  `site/design/ref/<game>/<type>.json` (game `evn`, `evo`, `ev`; type in ASCII, `shïp` as `ship`):
  what it is, the IDs the game reads, the resources linked to it by number, every field (offset, kind,
  what it does, special values, what it names) with flags bit by bit, the common mistakes, and for EV
  and EV Override what the porter does to it. Topics that span types (`topic-<name>.json`) explain
  control-bit expressions, string lists, graphics IDs and the like.
- **Checked.** `site/design/extract_ref.py --check` fails a note whose fields don't cover every byte of
  the record or whose size doesn't match Nova's own records, and warns where a field boundary
  disagrees with the editing templates (ResForge's for Nova, Ambrosia's for EV Override and EV).
- **Built from the games.** `extract_ref.py` then reads every resource in three data sets: Nova CE's
  own Nova Files, and Ambrosia's own Mac OS X releases of EV Override and EV, which run on Nova's
  engine and so use Nova's records. Their data is in each app's `Contents/Resources/Nova Files` as
  resource forks; `--evo-dmg` and `--ev-dmg` mount a disk image read-only, copy the forks to
  `generated/base-data/<game>/` and detach. It decodes the records with Nova's notes and writes
  `generated/site-art/ref/`: the notes joined per game, each game's names, each type's records,
  what names what (fields and linked IDs, both ways), and which control bits each expression tests
  and sets. Like the sprites, nothing from the games enters git; `bundle.py` copies it to `art/ref/`.
  Descriptions' text and the pictures aren't published, only their IDs, names and sizes.
- **Read twice.** Unless `--no-evedit`, the build lists every file with EV Edit's command line
  (`evedit info`), reads every data record with it (`evedit read`), and compares each number with
  its own. The result is on each Default IDs page. The only disagreement is a planet's defence count
  (`spöb` offset 30), which EV Edit splits into bit fields and the Bibles read as one decimal code.
- **The conversions the launcher plays.** For EV Override and EV, each record is compared with the
  same type and ID in andrews05's EV Override for Nova and EV Classic for Nova (`inputs/tcs/`): absent
  there, renamed, or the fields whose values differ. Default IDs marks those records, lists the
  differing fields with both values when one is opened, and sums up each type (changed, left out,
  added) in the side panel.
- **`docs.html?game=evn|evo|ev`**: an overview of that game's types and topics, `&type=ship` a type,
  `&topic=ncb` a topic. A type's page: the IDs (with what the base game uses and what's free), linked
  by number, the field table, what it names and what names it, mistakes, notes, porting. Tabs switch
  game and keep the type.
- **`ids.html?game=evn|evo|ev&type=ship&id=128`**: a base game's resources by type, with the key
  fields the notes pick (`show`), a find box over IDs, names and values, and a record's details on a
  click: every field decoded, links to what it names, what's linked by number, and what names it.
  The side shows the free IDs in the game's range. `type=bits` lists every control bit the base
  game's expressions mention, with what tests and sets it, and the unused ones. Other resources
  (`PICT`, `snd `, `STR#` and the rest) list ID, name, size and dimensions.

### Each plug-in's own picture

- **Where it comes from.** The converter picks one picture from the plug-in's own graphics and
  writes it as a small PNG, no bigger than 128 on its longest side and never enlarged. It picks one
  of the plug-in's own new ships, at random but always the same one for the same file: its
  shipyard picture, else its sprite's first frame (pointing north, trimmed, see-through round the
  edges). A plug-in with no new ships gives a planet, an outfit or a targeting picture instead.
  Only items the converter made an `.evn` for, with graphics of their own, get one.
- **The field.** `picture`, at the top of the item, right after `path`:
  `{"file": "1442.png", "path": "archive/evn/1442/<sha256[:12]>/1442.png", "width": 128,
  "height": 91, "size": 6123, "sha256": "<64 hex>", "of": "shipyard", "from": "PICT 5000"}`.
  `path` is on R2. `of` is `shipyard`, `ship`, `planet`, `outfit` or `target`; the item page's
  caption says which ("The plug-in's own shipyard picture"). The converter also keeps a copy at
  `generated/plugins/pictures/<file>`.
- **Where pages load it from.** `files.evedit.net`, at its `path`, as the launcher does (decided
  2026-12-01, with the live archive). The address holds the start of the picture's SHA-256, so a
  changed picture gets a new address. Only `extract_art.py`'s stand-ins, which have no `path`, load
  from the site's own `art/pics/`.
- **How it's drawn.** Fitted to its box, with its width and height set so nothing jumps while it
  loads. A card's box is 164 x 92, the detail panel's 300 x 176, the item page's shipyard 240 x
  220. A smaller picture grows by whole steps, up to 3x on a card and 4x elsewhere, with sharp
  pixels like the game's sprites. A bigger one shrinks to fit. A missing item's card stays grey.
- **No picture, or one that won't load.** The item keeps the old look. On the item page that's
  the turning game sprite, captioned "No picture of its own: a ship from the game".
- **In the mockup.** `extract_art.py` reads the converter's `picture` for the three sample items
  (PlugPack V18, Polycon EV, NeoPlanets) from `generated/plugins/index.json` and the local copy.
  Until the converter has run on them it makes stand-ins by the same rules: PlugPack's shipyard
  picture (PICT 5672), Polycon's one new sprite (12 x 20 trimmed, which shows the sharp 3x step)
  and NeoPlanets' first planet. It writes `pics/<id>-<sha12>.png` and `pics/pictures.js`, the
  pictures as `index.json` gives them; the pages read that in place of `index.json`. `bundle.py`
  copies both into `art/pics/`.

## Two files per item

The owner asked for this on 2026-12-01. Each item's page offers both its file and the original:

- **Ours** (`.evn`, `.evo`, `.ev`) is the main download. It's the only one the launcher's Archive and
  the in-game plug-in list show.
- **The original** is offered byte for byte as Ambrosia served it (`.sit.hqx`, `.sit`, `.bin`,
  `.zip`...), for people on old Macs and PCs. Only the website offers it, on the item page and in
  the archive's detail panel. It appears under ours as "Original file", with its format and size.
  The format comes from the file's extension, or from its contents when it has none (one EVO file is
  MacBinary with no extension, so it shows as `.bin`). The download keeps Ambrosia's file name.
- **Utilities stay as they were** (the owner decided on 2026-12-01). Tools made for EV, EVO and
  Nova, such as EV Edit, EVNEW, NovaTools, SpacePort and ThemeMaker, get no file of ours, even when
  they hold game data: the original is their only download. Old copies of these tools still matter
  to people on old machines, but the converted files are for EVN-Native.
  - In `index.json` their status is *As is* (`asis`), or *Missing* when the original holds nothing.
    They have no `file`, `size`, `sha256` or `path` of ours, and the converter doesn't make one.
- **Guides** are read in the library, and their original sits beside it. Their status is *Web page*
  (`page`), or *Missing*. Only the ones below have a file of ours.
- **Guides that hold game data** get ours too (the owner decided on 2026-12-01). Game data means any
  of Nova's 23 data types, the `TYPES` in [tools/nova_types.py](../../tools/nova_types.py), such as
  `chär`, `shïp`, `spöb`, `sÿst`, `cölr`, `shän` and `spïn`. A tool's own interface (`DITL`, `DLOG`,
  `MENU`), editor templates (`TMPL`) and bare pictures don't count.
  - In Nova's collection, 6 qualify: AddShips, EV-Nova Guide, PaintOutfitTutorial, SAE Development
    Package, ShpBits and TutorialsInS.
  - They keep their category, and the launcher's Archive lists them with it.
- **Missing items** still offer their original when it holds anything. For example, a StuffIt
  archive our converter can't open may still open on an old Mac. The original isn't offered when
  there's nothing in it. The 2026-12-01 survey of the owner's archive found three kinds:
  - empty files (19)
  - stand-ins saved in the file's place: eight-byte files reading "EV-Edit", left when a Mac file
    lost its resource fork (6), and ARPIA2's 83-byte redirect page (1)
  - zips holding only empty files, like Dësc Fixer's
  The converter decides which originals are offered, and says so by leaving out `source.path`.
- **An original that's a folder rather than one file** is offered as a zip we make. That's the
  case for the Colosseum TC Teaser, which has no Ambrosia number. The zip is stored, not
  compressed, so every file inside is byte for byte what's in the folder. `.DS_Store` is left out.
  Its files are already MacBinary and RTF, so nothing is lost. The zip has its files in sorted
  order with their own dates in UTC, so building it twice, on any machine, gives the same SHA-256.
- **A plug-in Ambrosia had in parts is one item** (the owner asked for this on 2026-12-01):
  - The plug-ins: Ashen Galaxy (1475-1478), Colosseum 1.1 (1534-1535), Colosseum 1.2 (1536-1537)
    and Unity (2131-2132).
  - The item's `id` is the first part's number, and its name drops "part N". Ours is one file
    made from all the parts.
  - The original is a stored zip of the parts' downloads, byte for byte (`source.kind` is
    `"parts"`).
  - `source.parts` lists each part's number, name, file, size, SHA-256 and Ambrosia figures. The
    page lists them under the Original files button.
  - The item's own Ambrosia figures are the parts' together: downloads and votes added up, the
    rating weighted by votes, the latest date.
- **Labels:** `source.zipped` is true for both kinds, and the button says "Original files, zipped
  here" instead of claiming Ambrosia's bytes.

## Where the files live

The site, `index.json` and `mirror.json` are on DreamHost. The downloads are on Cloudflare R2, at
`files.evedit.net`, which has no download fees. Every file's address includes the start of its
SHA-256, so an address always serves the same bytes. A new version gets a new address, and old
copies of `index.json` keep working.

**`index.json` lives in three places** (asked for 2026-12-01), so the launcher's Archive still lists
every item, with working download links, when DreamHost is down:

1. `evedit.net/archive/index.json`, on DreamHost: the one the site is built from.
2. `files.evedit.net/archive/index.json`, on R2: the same bytes, uploaded with each release. Its
   links point at R2 too, so it needs nothing from DreamHost.
3. Inside the launcher's installer: the latest copy at build time, as with `mirror.json`.

- **The launcher** fetches every 7-14 days or when asked. It tries 1, then 2. It keeps the last copy
  that loaded, and only on a first run with neither host reachable does it fall back to 3.
- **Uploads:** the files go up first, then `index.json` to R2, then to DreamHost. That way a
  published list never names a file that isn't there.

| Address under `files.evedit.net` | What |
| --- | --- |
| `archive/<game>/<item id>/<first 12 hex digits of SHA-256>/<file name>` | each item's file and its original, side by side; `<game>` is `evn`, `evo` or `ev`, and `<item id>` is the item's `id` (below) |
| `mirror/<id>/<first 12 hex digits of SHA-256>/<file name>` | the game and TCs, as on download.escape-velocity.games, for when that site is down ([tools/mirror.py](../../tools/mirror.py)) |
| `mirror/mirror.json` | the list of those, also at `evedit.net/archive/mirror.json` |
| `archive/index.json` | the archive's list, the same bytes as `evedit.net/archive/index.json` |
| `archive/ids.txt` | every item's `id`, one per line: the items the ratings service accepts |

- **An item's `id`** is a string, and it never changes once the item is posted:
  - its Ambrosia add-on number, as digits (`"1891"`)
  - for an item with no number, a slug of its name: lowercase ASCII letters and digits, with each run
    of anything else turned into one `-` (`"red-cube"`, `"colosseum-tc-teaser"`). A slug must
    have a letter in it, so it can't clash with a number: a name with no letters gets `item-` in
    front. If two items' slugs match, the later one gets `-2`.
  - Items published from EV Edit later get slugs the same way.
  - The 2026-12-01 conversion found 8 items with no number: 7 in Nova's Misc folder and the
    Colosseum TC Teaser. The two unnumbered "Colosseum 1.2 Part" folders were unzipped copies of
    1536 and 1537, so they're left out.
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

## The porting tracker

Asked for by the owner: how far each game's plug-ins are made to work with Nova's engine (M5). It's
on the home page, below *Where it stands*; M5's line and the news link to it.

- **One bar per game:** EV Nova plug-ins → `.evn`; EV plug-ins → `.ev`, for EV Classic for Nova;
  EV Override plug-ins → `.evo`, for EV Override for Nova. Each shows done of total and its
  percentage. The bar is split into tested (white), converted or ported (made: grey or amber, as in
  the archive), failed (red) and to do (empty).
- **Total** is the archive's files less those skipped (nothing to port: guides, utilities) and those
  missing (not in the archive). Those two are counted under the bar. **Done** is converted, ported and
  tested.
- **What's left:** the failed entries, each with its game and why. The first 8 show; the rest open
  under "N more".
- **The data:** `archive/porting.json`, which the converter writes beside its `index.json`, on
  `files.evedit.net`:

  ```json
  {"format": 1, "updated": "…", "archives": [{"game": "EV Nova", "target": "evn", "from": "…",
    "files": 1845, "converted": 0, "ported": 0, "tested": 0, "missing": 0, "failed": 0, "skipped": 0,
    "todo": 0}], "failed": [{"game": "…", "file": "…", "why": "…"}]}
  ```

  Each archive's counts add up to `files`.
- **Until it loads,** the tracker shows a sample, labelled "Sample numbers". The file is published
  and `PORTING.live` in `site.js` is true. The page reads it once the R2 bucket's CORS lets
  `https://evedit.net` read it, as the archive will need for `index.json`. On this computer,
  `?porting=/path/to/porting.json` reads a local copy.

## Ratings

Asked for 2026-12-01: players can rate every item, with no accounts.

- **One rating per item from each network.** A rating is 1 to 5 stars. Rating again from the same
  network changes your rating instead of adding one, and you can take it back. A network is the
  IPv4 address, or an IPv6 address's first 64 bits, because one home gets a whole /64 and can hop
  between its addresses.
- **What that costs.** Without accounts, this is the best cheap check, and it has two gaps:
  - people sharing one address share one rating: a household, an office, or a phone carrier that
    puts many customers behind one address
  - someone who changes network (a VPN, a phone off Wi-Fi) can rate again

  The limits below keep that small.
- **No address is stored.** Each rating is kept under a keyed hash, HMAC-SHA256 of the item and
  the network with a secret only the service has. The hash can't be turned back into the address
  without the secret. The same network gets an unrelated hash for each item, so nobody can follow
  one voter across the archive. Ratings keep the time they were last set, nothing else.
- **Limits:**
  - 60 ratings per network per hour.
  - Only items in `archive/ids.txt` can be rated.
  - A browser may rate only from evedit.net: a request from any other site's page is refused. A
    rating must be sent as JSON, which browsers can't do across sites without asking first, so
    another site can't rate from its visitors' browsers.
  - The launcher sends no origin, and is let through.
- **Shown beside Ambrosia's.** "Rating now" (ours: the average and how many players) sits beside
  "Rating then" (Ambrosia's saved figures). The two are never merged. The archive can sort by
  either.
- **Where you rate:** the item page under the downloads, the archive's detail panel, and the
  launcher's Archive. Tiles don't show ratings, and missing items can't be rated.
- **The service:** a Cloudflare Worker at `api.evedit.net` with a D1 database,
  [site/api/](../api/): `ratings.js`, in the same Worker as the submissions. Like the downloads,
  it needs nothing from DreamHost. Cloudflare's free plan allows 100,000 requests a day.

| Request | Answer |
| --- | --- |
| `GET /v1/ratings.json` | every rated item's average and count, cached for 5 minutes. The site and the launcher fetch it with `index.json` |
| `GET /v1/rating/<id>` | one item's average and count, and this network's own rating (`mine`) |
| `POST /v1/rating/<id>`, `{"stars": 1-5}` | rates or changes it. `{"stars": 0}` takes it back. Answers as the GET does |

- **Cleaning up a flood:** the owner removes it by item and time, then rebuilds the totals, with
  `npx wrangler d1 execute evedit-ratings --remote --command` and this SQL:
  `DELETE FROM ratings WHERE item = '…' AND at BETWEEN … AND …; DELETE FROM totals; INSERT INTO
  totals SELECT item, SUM(stars), COUNT(*) FROM ratings GROUP BY item;`
- **Live** since 2026-12-01. The site reads and sets ratings at `api.evedit.net`.

## Thanks

The home page ends with *With thanks*: the people who made the games and keep them running, then
the plug-in makers whose add-ons were downloaded most.

- **Who made what** (from the owner, 2026-12-01). EV Nova was made by Matt Burch (the engine) and
  ATMOS (scenario, art and sound), and published by Ambrosia Software. It came out first for Mac
  OS 9 and Mac OS X, and later for Windows. ATMOS, a group of students and now defunct, helped
  bring it to Windows. Peter Cartwright designed EV Override. Geek worked on WineNova (EV Nova
  under Wine). Andrew Welch founded Ambrosia. Add no dates or details beyond these.
- **EV Nova CE's contributors**, from CE's git history (as in `data/hector.json`, edition `nova`,
  source `ce-git`): Andrew Simmonds (andrews05), any screen size and TCs from .nplay files;
  FunkyFr3sh, the build and patch tools and switching between a window and full screen;
  SeverianVoid, memory raised from 1 GB to 2 GB; Throstur, an off-by-one fixed in the ship stats.
- **EV Classic for Nova and EV Override for Nova are Andrew Simmonds's ports.** Their About text
  says "Ported to the Nova engine by Andrew Simmonds", and their `.nplay` author is Andrew
  Simmonds. Ambrosia's index says *Guy*, who seems to have uploaded them (another listing says
  "Uploaded by Guy"), so the converter should take the TCs' own credit for `author`.
- **Downloaded most on Ambrosia.** Every maker whose add-ons were downloaded 30,000 times or more in
  all, from Ambrosia's own counts. An add-on counts for a maker only when its index entry names
  them, or its description does in so many words ("By X", "created by X", "Creator: X", or a
  sign-off with their name). Initials alone (JB, AAC, SL) and e-mail addresses don't count. The
  list is ten names: AnubisTTP, David Arthur, MacDevil, Saaci Plank, Mr. Guru, Peter "Pace"
  Craddock, Qaanol, zapp, Eternal Light Studios, Denier-of-Soup. Each links to
  `archive.html?by=<name>`, so the converter's `author` field must use the same spelling.
- **Not on it, for want of a name.** Some of the most downloaded add-ons name no one: PlugPack
  (97,539), Ship Variants (62,796), the "-JB" cheats (93,943 together), EVNEW (33,475), Ultima for
  EVO (209,315) and Bounty Plus for EV (76,775). If the owner or the makers supply a name, they
  join the list. EV's and EVO's index entries rarely name anyone, so those games barely show yet:
  their best-counted maker is Coraxus, at 26,741.

## Cap'n Hector

The shareware ship in the exe is "Captain Hector, Shareware Enforcer". The real Cap'n Hector is a
parrot (from the owner, 2026-12-01): Hector D. Byrd, an African Grey, hatched on January 14, whose
keeper's posts are tagged Ambrosia Software. The site calls her *Cap'n Hector*, as the owner does.
Here she's retired, and she drops by to remember the good times and to thank the people who made
the games, never to sell.

- **When** (asked for 2026-12-01): within 15 seconds of a page loading (between 4 and 15, at
  random). She always comes on someone's first visit and on her hatch day, January 14. Otherwise
  she comes at most once a week, on about a third of visits.
- **Ship or parrot.** Usually her ship flies in from the upper right, turns to face you, and a
  hail opens in the corner (above the bottom edge on phones). About one visit in three, and always
  on her hatch day, she flies in herself, flapping, hovers beside the hail facing it, and her
  picture is in the hail's camera. It never blocks the page. *Thanks, Cap'n* sends her off;
  *All credits* goes to the thanks list on the home page.
- **Her picture** is drawn for this site in the game's chunky pixels (20 x 16, two wing frames, in
  `site.js`): grey feathers, a white face, a black beak, a red tail, and a captain's hat. It's
  not taken from any game or photo.
- **What she says:** one thank-you per visit, picked at random, never the same one twice running.
  Each line is for every game, or only for one game's pages (EV Nova's makers on Nova pages, EV's
  voice and music credits on EV's tab, EV Override's on its tab). The list is data
  (`hector.json` on the real site), so names can be added without code, and every name and fact
  comes from a source, as in the game's `data/hector.json` (Wikipedia, the EV Nova wiki, the About
  screens, CE's history, the owner). Later the site's list could be built from that file, so
  there's one list of credits.
- **Reduced motion:** no flight and no flapping; the hail just appears.
- **Her ship** is the one each game gives its Shareware Enforcer, as her in-game visits use it
  (`data/hector.json`, `ship`), and it follows the page's game:
  - EV Nova, the All tab and Other TCs: a Starbridge (shïp 133).
  - EV Override: a UE Destroyer (shïp 131 in *EV Override for Nova*).
  - Escape Velocity: a Confederate Frigate (shïp 133 in *EV Classic for Nova*).
- **Hail her yourself:** every page's footer has *Hail Cap'n Hector*, and the home page's thanks
  list has the button too. A hail you ask for counts as her visit for the week. Add `?hector` to a
  page to hail at once, or `?hector=parrot` / `?hector=ship` to choose.

## Accessibility

- White on black for text, `#888` for secondary text (5.9:1 on black). Status and game are always
  named in words.
- Every control works from the keyboard. Focus shows as an accent outline.
- Motion (starfield, turning ships, flights, the pulsing bar) stops under `prefers-reduced-motion`.
- Sprites are decoration (`aria-hidden` or empty `alt`), except the item page's ship, which is
  labelled.

## Submitting a plug-in

Asked for 2026-12-01: anyone can send a plug-in, players try it, and what they approve joins the
archive, after the Ambrosia items. The owner decided:

- **Anyone can submit, with no account.** Each EV Edit install, and each browser that uses the
  site's uploader, gets a key of its own. The key is the author: only it can send new versions of
  that author's plug-ins, and those replace the old version at once.
- **Players review, in the launcher.** The launcher's plug-ins screen has an option, *Review
  plug-ins not yet published*. With it on, waiting plug-ins show beside the others. A player tries
  one and gives it a thumbs up or down. **4 thumbs up publish it** (a setting). **2 thumbs down hold
  it** for the owner. The site has no review page.
- **Published within minutes,** in the archive and the launcher, with no site release in between.
- **The owner, Tagban, can override:** publish without votes, pull a plug-in or a version, and
  their own plug-ins publish at once.
- **Keys can be asked for.** An author who lost their key, has a new computer, or made plug-ins in
  the Ambrosia years asks the owner through a form. It always asks for an e-mail address, used only
  to check they're the author and never published.

EV Edit's *Publish* is the same thing from inside the editor: the same keys, nicknames and queue.

### Keys and nicknames

- **A key** is an Ed25519 key pair, made by EV Edit, the launcher, or the browser (kept in
  IndexedDB). The submit page offers *Save your key* (`evedit-key.json`) and *Use a saved key*;
  EV Edit can load the same file, so both post as one author.
- **A nickname** belongs to the first key that uses it. Nicknames are 2 to 32 letters, digits,
  spaces, `.`, `-` or `_`, compared ignoring case. The owner's nickname, Tagban, is kept for the
  owner's keys.
- **More than one key per nickname:** an author with a key links another (a second computer, or EV
  Edit beside the browser). Both keys sign the link, so nobody can attach a key they don't hold.
- **Whose plug-in it is:** the nickname that first published an item owns it. The owner can also
  give an item to a nickname, such as an Ambrosia-era plug-in to its proven author.
- **Every request that acts for someone is signed.** The signature covers the method, the path,
  the time, a random nonce and the SHA-256 of the body, so it can't be reused for anything else.
  It's refused after 5 minutes, or when it's been seen before.
- **Nothing personal is public.** Limits and votes use keyed hashes of the network, as ratings do.
  The only personal detail kept is the e-mail address from a key request. See below.

### Asking for a key

`key.html`, linked from the submit page. For:

- a lost key, or a new computer with no old key to link from
- claiming plug-ins from the archive as their author, so they can send new versions
- anything else the owner should look at

| Field | |
| --- | --- |
| nickname | the one they have, or want |
| e-mail | **required, private:** used only to check they're the author, never published |
| what for | lost key, claiming plug-ins, other |
| which plug-ins | archive numbers or addresses, when claiming |
| proof | anything the owner can check: an old readme naming them, their site, the address in the readme |

- The browser's key goes with the request, so granting it gives that key the nickname and the
  plug-ins. No key is sent by mail.
- **Where the address lives:** only in the service's database, with the author's record. Only the
  owner's tools show it. It's in no public file, page or `index.json`. It stays so a later request
  can be checked against it. The author can ask for it to be deleted.
- **The owner can change an author's address** from the owner's tools. Every change, grant and
  override goes in a private log: who, what, and when.
- Requests are checked for bots (Turnstile), and each network can send 3 a day.

### What a submission is

| Field | |
| --- | --- |
| the file | one file, up to 100 MB (the most Cloudflare's free plan takes in one request) |
| `name`, `version` | as the archive shows them |
| `game` | EV Nova, EV Override, Escape Velocity, or a TC by name |
| `category` | Plug-ins, Cheats, Guides or Misc. No programs, so no Utilities |
| `description` | plain text, up to 2,000 characters |
| `by` | who made it, as the page credits them; the nickname if left empty |
| `credits` | anything borrowed: what, from which plug-in or source, and by whom (graphics, sounds, code) |
| `updates` | optional: the archive item this is a new version of |
| rights | a tick: "I made this, or its makers let me share it; it may be shared free on evedit.net and converted" |

**Files it takes** are those the launcher's own converter reads, so any player can try them: our
`.evn`, `.evo` and `.ev`; a Windows `.rez`; a `.zip` (of `.rez` files, or of Mac files with their
`._` forks); BinHex (`.hqx`); MacBinary (`.bin`). A StuffIt, Compact Pro or disk image file is
refused with "Unpack it and zip what's inside". A bigger TC: ask the owner.

### Checks as it arrives

The service checks every file from its contents, not its name:

- it's one of the kinds above, and the SHA-256 the browser sent matches the bytes
- it holds no programs: no Windows, Mac or Linux executables, no scripts, nothing encrypted, no
  paths that climb out of their folder
- it isn't already in the archive (by its SHA-256, or ours), or already waiting
- a bot check: Cloudflare Turnstile, with no puzzle, unless the key's nickname has published before
- limits: 5 submissions per network a day, 3 waiting per nickname, and the queue holds at most
  2 GB. When it's full, the page says to try later

What fails is *refused*, with the reason, and its file is deleted. What passes is *waiting*,
except:

- **a new version of the author's own plug-in** (`updates` names an item their nickname owns) is
  published at once and replaces the old version. Naming someone else's item changes nothing: it
  waits for votes and becomes an item of its own, unless the owner publishes it as the new version
- **the owner's own** is published at once

### Reviewing: votes in the launcher

With *Review plug-ins not yet published* on, the launcher's plug-ins screen lists waiting plug-ins,
marked as such, with their thumbs so far. A player:

1. downloads one. Waiting files are in a private bucket, never on `files.evedit.net`; the service
   hands them only to a signed launcher, and notes which key fetched it
2. lets the launcher convert it, as for a plug-in a player brings, and sees what it changes and
   what it overlaps
3. plays it
4. gives it a thumbs up, or a thumbs down with a note for the author. A vote can be changed

**Counting each person once:**

- One vote per key, and one per network, for each plug-in. A second key on the same network is
  refused: "someone on this network has voted on it".
- Only after that key has downloaded it.
- Only from keys at least a day old, so making new keys doesn't make new votes.
- Not from the author: not from their nickname's keys, nor from the network they sent it from.
- Only from the launcher, never from a web page.

**What votes do:**

- **4 thumbs up** (`votes_needed`, a setting in the owner's tools) publish it.
- **2 thumbs down hold it.** It stays out of the archive until the owner publishes it, rejects it,
  or the downs are taken back.
- The author sees the count and every thumbs-down note on the submit page.

**Publishing it:**

- The file goes into the archive's place on R2, `archive/<evn|evo|ev|tc>/<id>/<sha12>/<file>`,
  as for every item, and into `added.json`.
- It's published as sent. When it isn't already an `.evn`, `.evo` or `.ev`, the launcher converts
  it on install, as it does a plug-in a player brings. The next release's batch tool adds ours.
- Its status is *tested* when players voted it in (four people played it), and *converted* when the
  owner or its author's update published it.
- Its `id` is a slug of its name, as for unnumbered items (`"red-cube"`). A new version keeps it.

### The owner's tools

In the owner's launcher, behind the owner's key:

- **The queue:** everything waiting or held, with each vote and note. Publish any of them without
  votes, or reject it with a note to the author.
- **Published items:** pull one (it leaves `added.json`; its files stay for the record), or put an
  earlier version back.
- **Key requests:** each with its e-mail address and proof. Grant (the key gets the nickname, and
  any plug-ins named) or decline with a note.
- **Authors:** look one up by nickname: their keys, their plug-ins, their address. Change or delete
  the address.
- **Settings:** `votes_needed`.
- **The log:** every override, grant and address change.

The owner is whoever holds a key of the nickname Tagban. The first is set once in the service's
settings (`OWNER_KEY`). More are linked from it, as any author links a second computer. If every
owner key is lost, a new `OWNER_KEY` and a redeploy restore it.

### Going live: `added.json`

- Published items are listed in `added.json`, in `index.json`'s shape, with `source.kind` set to
  `"submitted"` and `submitted: {nickname, seq}`. It's at `files.evedit.net/archive/added.json`
  and at `api.evedit.net/v1/added.json`, which the website reads.
- **The archive page and the launcher's Archive read both:** `index.json`, then `added.json`.
  Items in `added.json` that `index.json` doesn't have go after the archive's, in the order they
  were published. When both have an item, the newer wins: `index.json` records the last `seq` it
  folded in (`added_through`), and an item in `added.json` with a higher `seq` is newer.
- **At the next release,** the site build folds `added.json` into `index.json` and gives the new
  items their own pages. Nothing is taken out of `added.json`, except by the owner pulling it.
- Ratings accept published items at once.
- Until a release gives an added item its page, its card opens the archive's detail panel.
- The archive marks them *New* and credits the nickname: "sent in by <nickname>".

### The submit page

`submit.html`, linked from the archive's header and every footer:

- the form, with the rights tick and the bot check
- **Your submissions:** what this browser's key has sent. Each is *waiting* (with its thumbs, such
  as "2 of 4"), *held*, *published* (linked), *rejected* (with the owner's note) or *refused* (with
  the reason). Thumbs-down notes show under it. A waiting one can be taken back.
- *Save your key*, *Use a saved key*, and *Ask for a key*

### The service

The same Worker as ratings, at `api.evedit.net`, in [site/api/](../api/): `worker.js` routes,
`ratings.js` and `submissions.js` do the work, `inspect.js` checks files, `schema.sql` holds it
all, and `test.mjs` tests it under Node with SQLite standing in for D1.

| Request | Who | |
| --- | --- | --- |
| `POST /v1/submissions` | author | the fields and the file's name, size and SHA-256; answers with an `id` |
| `PUT /v1/submissions/<id>/file` | author | the file; checked as it arrives |
| `GET /v1/submissions` | author | this key's nickname, submissions, thumbs and notes |
| `DELETE /v1/submissions/<id>` | author | takes back one still waiting |
| `POST /v1/keys` | author | links another key to the nickname; both keys sign |
| `POST /v1/key-requests`, `GET /v1/key-requests` | anyone | ask for a key; see the answer |
| `GET /v1/added.json` | anyone | the published items |
| `GET /v1/pending` | launcher | what's waiting, with thumbs and this key's own vote |
| `GET /v1/pending/<id>/file` | launcher | the file |
| `POST /v1/pending/<id>/vote` | launcher | `{"up": true}`, or `{"up": false, "note": "..."}` |
| `GET /v1/owner/queue` | owner | waiting and held, with every vote |
| `POST /v1/owner/submissions/<id>/publish`, `/reject` | owner | override |
| `POST /v1/owner/items/<id>/pull`, `/restore` | owner | take an item down; put a version back |
| `GET /v1/owner/key-requests`, `POST .../<id>/grant`, `.../<id>/decline` | owner | key requests |
| `GET /v1/owner/authors/<nickname>`, `POST .../email` | owner | an author's keys, plug-ins and address |
| `POST /v1/owner/items/<id>/owner` | owner | gives an item to a nickname |
| `GET /v1/owner/items/<id>` | owner | an item's versions, whose it is, and whether it's pulled |
| `POST /v1/owner/keys/<key>/remove` | owner | a lost or stolen key stops speaking for its author |
| `GET`, `POST /v1/owner/settings` | owner | `votes_needed` |
| `GET /v1/owner/log` | owner | the private log |

Signed requests carry `Evedit-Key` (the public key, base64url), `Evedit-Time` (Unix seconds),
`Evedit-Nonce` (16 or more random bytes, base64url) and `Evedit-Signature`: Ed25519 over
`evedit-v1`, the method, the path, the time, the nonce and the body's SHA-256 in hex, one per line.
For a file upload, the body's SHA-256 is the one given when the submission was made, and R2 refuses
the bytes if they don't match.

- **Trying it on this computer:** `node site/api/dev.mjs` runs the same code with everything in
  memory and the bot check always passing. It writes an owner key and four player keys (old enough to
  vote, each on a pretend network of its own, sent as `X-Dev-IP`) to `generated/api-dev-keys.json`. Open the pages with `?api=http://127.0.0.1:8787`, which
  works only on `localhost` and `127.0.0.1`. `node site/api/test.mjs` tests ratings, the file
  checks, submitting, voting, key requests and the owner's tools.
- **With `API.live` false** in `site.js`, the submit and key pages keep what's sent in the browser,
  with sample submissions, and ratings stay in the browser.

**Live** since 2026-12-01: `tools/setup_api.sh` put the service up, and `site.js` has `API.live` true
and the Turnstile site key. Still to come: the launcher's plug-ins screen option and the owner's
tools.

## To decide

- The site generator. The site is about 2,000 item pages from `index.json`, plus Markdown docs and
  converted documents.
- The address for takedowns (the mockup says `takedown@evedit.net`).
- Cloudflare Turnstile (its check for bots, with no puzzle) on the website's rating, if floods
  show up. It can't guard the launcher, so it's off to begin with.
- A fallback if the evedit.net domain itself lapses. `files.evedit.net` would go with it. R2 can
  also serve the bucket at its own `r2.dev` address. Cloudflare rate-limits that and says it's
  for testing, but as a launcher's last resort it would keep downloads alive. It's off until the
  owner turns it on in the bucket's settings.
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
