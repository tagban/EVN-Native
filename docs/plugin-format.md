# How EV plug-in files are built

This document describes the files that EV, EV Override and EV Nova plug-ins are made of: how they're laid out byte by byte, how they travel between machines, how the game combines them, and the files EVN-Native adds. It's for anyone who reads or writes these files: the converter, the launcher, EV Edit, and plug-in makers.

What's here was checked against real files on 2026-11-30:
- EV Nova Community Edition r4's own `Nova Files`: 21 `.rez` files, 8,362 resources.
- The Ambrosia add-on archive: 83 Mac Nova plug-ins whose resource forks were kept as AppleDouble files, and the BinHex and MacBinary headers of every file.

Every field of every Nova resource type, with offsets, is in [plugin-types-nova.md](plugin-types-nova.md). That table is generated from ResForge's templates, and each type's size matches its records in Nova's own files.

Status: the containers (sections 1 to 6) are complete. The media formats (section 7) and EV and EV Override's own layouts (section 8) are outlines to fill in.

The Rust crate `crates/evfiles` reads and writes resource forks, Nova's `.rez`, BinHex, MacBinary, AppleDouble and our `.evn` (sections 3 to 6), and `evn-convert` (`crates/evn-convert`) is the batch converter. The crate reads every `.rez` in CE's `Nova Files` and writes it back byte for byte (its test, `crates/evfiles/tests/nova_files.rs`).

## 1. Resources

A plug-in is a set of **resources**. Each resource has:

| Part | What it is |
| --- | --- |
| Type | four bytes, usually letters, such as `shïp` or `PICT`. Nova's types use accented letters. |
| ID | a signed 16-bit number. Nova's own data starts most types at 128. |
| Name | up to 255 characters of Mac Roman text. The game mostly ignores it; editors show it. |
| Data | the bytes. For most of Nova's data types this is a fixed-size record. |

**Type codes are Mac Roman bytes.** `shïp` is `73 68 95 70`. In UTF-8 the same text is five bytes (`73 68 C3 AF 70`). Code that handles these files has to compare the four Mac Roman bytes and convert only for display. The accented letters Nova uses:

| Letter | ï | ë | ö | ü | ÿ | ä | ç |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Mac Roman | `95` | `91` | `9A` | `9F` | `D8` | `8A` | `8D` |

**Two kinds of type:**
- **Game data:** `shïp`, `wëap`, `oütf`, `mïsn`, `spöb`, `sÿst` and 17 more. Each is a record of one fixed size; a `shïp` is always 1860 bytes. Only `dësc` varies: zero-terminated text, then a few fixed fields.
- **Media and text,** in the classic Mac formats: sprites (`rlëD`, `rlë8`), pictures (`PICT`), colour icons and patterns (`cicn`, `ppat`), sounds (`snd `), string lists (`STR#`) and single strings (`STR `). See section 7.

Plug-ins sometimes also carry editor leftovers (`TMPL`, `vers`, `icns`). The game ignores types it doesn't use.

## 2. How the game combines them

From CE's source (`src/paths.c`) and the strings in `EV Nova.exe`:
1. The game reads every `.rez` file in `Nova Files`, then every `.rez` file in `Nova Plug-ins` (or `Plug-ins`, the Mac name, if there's no `Nova Plug-ins`).
2. **A resource with the same type and ID as one read before it replaces that one.** A new ID adds something. That is the whole mechanism: a plug-in that changes a ship ships a `shïp` with that ship's ID, and a plug-in that adds a ship uses an ID that's free.
3. **So the order of files decides conflicts.** When two plug-ins change the same resource, the one read later wins. Windows returns a folder's files sorted by name; our runtime has to do the same (see *To check during M3* in [PLAN.md](PLAN.md)).
4. Shipyard and description movies (`.mov`) and music (`.mp3`) are separate files beside the `.rez` files, found by name. A `dësc` names its movie in its *Movie Filename* field.

**Linked IDs.** Many resources point to others by ID, in fields of type `id` in the field tables. Some links are fixed by numbering instead: the linked resource's ID is the first one's ID plus an offset, or one fixed ID. From ResForge's templates:

| Resource | Linked resource | Its ID |
| --- | --- | --- |
| `shïp` | `shän` (its graphics) | the same ID |
| `shïp` | `PICT` target picture | ID + 2872 (so ship 128 uses 3000) |
| `shïp` | `PICT` shipyard picture | ID + 4872 |
| `shïp` | `dësc` shipyard text | ID + 12872 |
| `shïp` | `dësc` text when hired as an escort | ID + 13872 |
| `oütf` | `PICT` outfitter picture | ID + 5872 |
| `oütf` | `dësc` outfitter text | ID + 2872 |
| `mïsn` | `dësc` offer text | ID + 3872 |
| `spöb` | `dësc` spaceport text | the same ID |
| `spöb` | `dësc` bar text | ID + 9872 |
| `gövt` | `STR#` ship greetings | ID + 6872 |
| `mïsn` | `STR#` cargo types | 4001 |
| `përs` | `STR#` comm quotes and hails | 7100 and 7101 |
| `spöb` | `STR#` stellar object types | 1100 |
| `sÿst` | `STR#` message buoys | 1000 |
| `nëbu` | `PICT` nebula images | 9500 and up |

A plug-in that adds a ship therefore adds a `shïp`, a `shän` with the same ID, and usually the pictures and descriptions at those offsets.

## 3. The Mac resource fork (the original form)

On classic Mac OS a file has two parts, the **data fork** and the **resource fork**. A Mac plug-in keeps everything in its resource fork; its data fork is empty. Copied anywhere that doesn't keep resource forks, a Mac plug-in becomes an empty file. Seven zips in the EV Nova archive hold plug-ins lost that way.

The resource fork's layout is Apple's (Inside Macintosh: *More Macintosh Toolbox*, chapter 1). Every number is big-endian. ResForge's own template file is stored this way, and it and the 83 archive plug-ins all read cleanly with this layout.

**Header,** 16 bytes at the start:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | offset of the resource data area |
| 4 | 4 | offset of the resource map |
| 8 | 4 | length of the data area |
| 12 | 4 | length of the map |

**Data area:** each resource's data, as a 4-byte length followed by that many bytes.

**Map:**

| Offset in map | Size | Field |
| ---: | ---: | --- |
| 0 | 16 | a copy of the header (or zeros) |
| 16 | 4 | reserved (a handle, in memory) |
| 20 | 2 | reserved (a file reference) |
| 22 | 2 | attributes of the whole file |
| 24 | 2 | offset of the type list, from the start of the map |
| 26 | 2 | offset of the name list, from the start of the map |

**Type list,** at its offset: a 2-byte count of types *minus one*, then 8 bytes per type:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | type |
| 4 | 2 | count of resources of this type, minus one |
| 6 | 2 | offset of this type's reference list, from the start of the type list |

**Reference list,** 12 bytes per resource:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 2 | ID |
| 2 | 2 | offset of its name in the name list, unsigned, or `FFFF` for no name. Big plug-ins have name lists over 32 KB, so reading it as signed loses names. |
| 4 | 1 | attributes (purgeable, locked, protected...; the game doesn't use them) |
| 5 | 3 | offset of its data, from the start of the data area |
| 8 | 4 | reserved (a handle, in memory) |

**Name list:** Pascal strings (a length byte, then Mac Roman text).

**Finder type and creator.** A Mac file also carries a four-letter type and creator, kept by the Finder rather than in either fork. They say which game a plug-in belongs to:

| Game | Type | Creator | Seen in the archive |
| --- | --- | --- | --- |
| EV Nova | `Npïf` | `Növä` | 78 files |
| EV Override | `Opïf` | `EsçO` | 1 file |
| Escape Velocity | `Mpïf` | `Mërc` | 9 files |

Most of the archive's plug-ins sit inside StuffIt archives, whose headers show the archive's type, not the plug-in's, so these counts are low. A Windows-format file kept on a Mac has the type `.rez`, with the creator of whichever editor saved it.

## 4. How Mac files travel

A resource fork and Finder info don't survive an ordinary copy, zip or download, so Mac files were always wrapped. The archive uses all of these, often two deep (StuffIt inside BinHex is the most common):

| Wrapper | Extensions | What it is |
| --- | --- | --- |
| BinHex 4.0 | `.hqx` | Plain text. A header line, then 6-bit-encoded data with run-length encoding (`90` repeats the previous byte). Holds the file name, type, creator, Finder flags, both forks and CRCs. |
| MacBinary I, II, III | `.bin` | A 128-byte header (name at 1, type at 65, creator at 69, data fork length at 83, resource fork length at 87), then the data fork and the resource fork, each padded to a multiple of 128 bytes. |
| AppleDouble | `._name`, often under `__MACOSX/` in a zip | What macOS writes when it zips a file with a fork. Magic `00 05 16 07`, then a list of entries. Entry 2 is the resource fork, entry 9 the Finder info. |
| StuffIt | `.sit`, `.sitx`, `.sea` | Archives that keep both forks and Finder info. Several formats with their own compression; a `.sea` is a Mac application that unpacks itself. |
| Compact Pro | `.cpt` | A rival archive format, also keeping forks. |
| Disk images | `.dmg`, `.img` | Whole disk images. |

BinHex, MacBinary and AppleDouble are simple enough to read directly. StuffIt and Compact Pro need real decompressors; The Unarchiver's `unar` (1.10.7) reads nearly all of them. In the EV Nova archive, 603 of the converted downloads came out of archives it opened; it couldn't read 15 StuffIt X archives, and it doesn't read disk images (`.dmg`, `.img`), which `hdiutil` can open on a Mac.

**What the archive's files actually do** (from converting the EV Nova archive, 2026-11-30):
- **Names don't say what's inside.** MacBinary files sit in zips under plain names with no `.bin`, and files named `.sit` are often MacBinary. Look at the bytes, not the extension.
- **MacBinary with a wrong CRC.** Some Mac tool wrote MacBinary II and III headers whose CRC at 124 is garbage (often `0185`). A reader that insists on the CRC misses them. Their headers still carry `mBIN` at 102 (III) or the version bytes 129 or 130 at 122 and 123, and their lengths fit the file.
- **ZipIt's `XtraStuf.mac`.** The Mac zip tool ZipIt kept a file's resource fork as a bare fork in a folder named `XtraStuf.mac` beside it (`XtraStuf.mac/name` is the fork of `name`), with no Finder info.
- **Bare resource forks.** Some files are just a resource fork saved as an ordinary file: they start with the fork header of section 3.
- **Pilots.** A Mac file of type `NpïL` (creator `Növä`) is a pilot, a saved game, not a plug-in. A couple were posted as cheats.
- **Split archives.** A few downloads are parts of one archive: a zip split into `001`, `002`, `003`, or a StuffIt archive in segments (`.sit.1`, `.sit.2`...). They have to be joined before they can be read.

## 5. Nova's Windows `.rez`

Windows has no resource forks, so EV Nova for Windows keeps the same resources in an ordinary file. The format comes from **Burgerlib**, Olde Skuul's cross-platform game library; ResForge's reader credits it. ResForge (MIT) reads and writes the format, and the same reading matches all 21 of CE's files.

**Endianness is mixed:** the header and entry table are **little-endian**, the map is **big-endian**, and the resource data is as it was on the Mac (big-endian).

**Root header,** 12 bytes, little-endian:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | the bytes `BRGR` |
| 4 | 4 | number of groups: 1 |
| 8 | 4 | header length: the bytes after this root header up to the first resource's data |

**Group header,** 12 bytes, little-endian:

| Offset | Size | Field |
| ---: | ---: | --- |
| 12 | 4 | group type: 1 |
| 16 | 4 | base index: 1 (entry numbers start here) |
| 20 | 4 | number of entries: one per resource, plus one for the map |

**Entry table,** 12 bytes per entry, little-endian, from offset 24:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | offset of the data, from the start of the file |
| 4 | 4 | size of the data |
| 8 | 4 | offset of the entry's name, counted from the end of the root header (byte 12); 0 for resources |

The **last entry is the map**. Its name, `resource.map`, follows the entry table as a zero-terminated string. Then comes the resource data, each resource's bytes with no length prefix, then the map.

**Map,** big-endian:

| Offset in map | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | offset of the type list, from the start of the map: 8 |
| 4 | 4 | number of types |

**Type list,** 12 bytes per type:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | type |
| 4 | 4 | offset of this type's resource list, from the start of the map |
| 8 | 4 | number of resources of this type |

**Resource list,** 266 bytes per resource:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | entry number (subtract the base index to index the entry table) |
| 4 | 4 | type, again |
| 8 | 2 | ID, signed |
| 10 | 256 | name: Mac Roman, zero-terminated, padded with zeros |

**Converting** a resource fork to a `.rez` keeps types, IDs, names and data, and drops the attributes. Two entries may point at the same bytes when their data is identical; ResForge writes files that way.

Burgerlib also has a newer variant: a 24-byte root header naming compression codecs, and 16-byte entries. ResForge writes it only for files over 512 MB. Nova's files don't use it; write the original.

**How CE's own files are laid out:** entries in the map's order, each resource's data once and in that order, the map last; types and resources in the order they were added (not sorted). Writing them that way gives back CE's files byte for byte.

**Files some editors wrote wrong.** Five of the archive's `.rez` files don't follow the layout exactly, in two ways. Since the game must read them, `evfiles` reads them the same way and writes them anew, correctly:
- The map's entry gives a size 8 bytes short; the map runs to the end of the file.
- A type's resource-list offset is wrong, while the list itself sits right after the previous type's. Each resource record repeats its type (offset 4), so a list found there can be checked. In the archive this hit only editor types (`DLOG`, `vers`, `TMPL`).

A few plug-ins also hold two resources with the same type and ID in one file. They're kept as they are.

**Names with zero bytes.** A resource fork's name is a length and its bytes, so it can hold a zero byte; a `.rez` name ends at its first one. Some Mac plug-ins have such names (`dësc` 7622 in the Unity plug-ins is `Vellos 34 dr` and two zeros). When a fork becomes a `.rez`, the name is cut at its first zero, and the notes say so. The game shows the name the same either way.

## 6. EVN-Native's files: `.evn`, `.evo` and `.ev`

These are the files the converter makes and the launcher, the archive and EV Edit work with. The design is in *Plug-ins and TCs* in [PLAN.md](PLAN.md). This section is the format, and it's a first draft: it can change until M5 ships.

**The extension says which game a file is for:**

| Extension | Game |
| --- | --- |
| `.evn` | EV Nova |
| `.evo` | EV Override, played as *EV Override for Nova* |
| `.ev` | Escape Velocity, played as *EV Classic for Nova* |
| a TC's own | that TC, named in its `tc.json` |

**Each is a zip under another name** (stored or deflated entries only), holding:
- the plug-in's `.rez` files, in the format of section 5. A plug-in can be one file, or keep its graphics and sounds in files of their own.
- any movies (`.mov`), music (`.mp3`) and fonts it brings
- its readme and other documents, as the author wrote them
- `plugin.json`, at the top of the zip

Renamed to `.zip` and unpacked, the `.rez` files work in CE on Windows, alongside the matching TC for `.ev` and `.evo`.

**`plugin.json`:**

```json
{
  "format": 1,
  "name": "Example Plug-in",
  "version": "1.2",
  "author": "Its author",
  "game": "EV Nova",
  "game_min_version": "1.1",
  "category": "Plugins",
  "files": ["Example Ships.rez", "Example Graphics.rez", "Example.mov"],
  "source": {
    "ambrosia_id": 1234,
    "file": "1234_Example.sit.hqx",
    "sha256": "…"
  },
  "converted": {
    "from": "mac-resource-fork",
    "by": "evn-convert 0.1.0",
    "status": "converted",
    "via": ["binhex", "stuffit5"]
  }
}
```

| Key | Meaning |
| --- | --- |
| `format` | the version of this layout |
| `game` | the exact name of the game the plug-in needs. The launcher goes by this, not by the extension. |
| `game_min_version` | the lowest version of that game it works with, if known |
| `category` | the archive's category: the folder it came from (`Plugins`, `Cheats`, `Guides`, `Utilities`, `Misc`) |
| `tc` | `true` for a total conversion: it brings its own `Nova Files`. Left out otherwise. |
| `files` | the files the game loads, in the order they should load: the `.rez` files sorted by name ignoring case (as Windows lists them), then movies and music. Documents are in the zip but not listed. |
| `source` | where it came from: the Ambrosia add-on number, the original file's name and SHA-256. For a download that was a folder, the zip the converter made of it (`source.zipped` in `index.json`). |
| `converted.from` | `rez` (repacked only), `mac-resource-fork`, `media` (movies or music only), `ev` or `evo` (ported to the Nova engine) |
| `converted.status` | `converted`, `ported`, `tested` or `missing` |
| `converted.via` | the wrappers the original came in, outermost first: `zip`, `appledouble`, `xtrastuf`, `binhex`, `macbinary`, `gzip`, `stuffit`, `stuffit5`, `stuffitx`, `compactpro`... |

**What goes in, and how it's named.** A Windows `.rez` is copied byte for byte (unless it had to be repaired: section 5). A Mac plug-in's resource fork becomes a `.rez` named after the file, with `.rez` added. Movies and music keep their names, with `.mov` or `.mp3` added when a Mac name had none. A Mac movie that kept its movie (the `moov` atom) in its resource fork is flattened as QuickTime does it: the `moov` is written after the data fork's atoms (the media's offsets count from the data fork's start, so they stay). A track that points at another file on its maker's disk (a movie renamed after it was saved) points at the movie itself instead. The notes say which. Readmes and other documents are kept as they are. Programs (`.exe`, Mac applications, Java classes) and desktop leftovers (`.DS_Store`, `Icon`) are left out. Folders that every file shares are dropped, except `Nova Files` and `Nova Plug-ins`; names are made safe for Windows (`\ : * ? " < > |` become `_`, and trailing dots and spaces go). Leading spaces stay: the game reads plug-ins in name order, and authors used them to load a plug-in first. A download holding the same plug-in twice (often a Mac copy and a Windows copy) keeps one. The zip is written the same way every time (fixed dates, fixed order), so converting a plug-in again gives the same SHA-256.

**`index.json`** lists every download the converter saw, whether or not it made a file: Nova's archive (`EVN_Files`), and with `--evo` and `--ev` also EV Override's (`EVO_Files`, with its index page `EVO_FilesList.htm`) and Escape Velocity's (`EV_Files`, which has no index page). Ambrosia's add-on numbers don't overlap between the three, so an `id` is unique over all of them. Two downloads are left out on purpose (`summary.left_out`), and nothing of theirs is unpacked or read: 1845 "Nova Files", pilot files and two small plug-ins posted under the game's own folder name (the owner, 2026-12-01), and 1123, withdrawn for its content (2026-12-01). A plug-in Ambrosia had in several numbered downloads ("… part 1", "… part 2", in one category) is one item, made from all its parts; an unnumbered folder that holds the same files as one of its parts (an unzipped copy) is left out, with a note on the item.

```json
{
  "format": 1,
  "games": ["EV Nova", "EV Override", "Escape Velocity"],
  "converter": "evn-convert 0.1.0",
  "summary": { "items": 1953, "by_status": { "converted": 961, "ported": 535, "...": 0 }, "by_game": { "EV Nova": { "converted": 961, "...": 0 } }, "by_category": {}, "zips": {}, "left_out": [{ "id": "1845", "file": "1845_Nova_Files.sit", "why": "…" }] },
  "items": [
    {
      "id": "1465",
      "name": "Arcade",
      "description": "…",
      "category": "Plugins",
      "game": "EV Nova",
      "status": "converted",
      "file": "1465_Arcade.evn",
      "size": 900563,
      "sha256": "e3b0c44298fc…",
      "path": "archive/evn/1465/e3b0c44298fc/1465_Arcade.evn",
      "picture": { "file": "1465.png", "path": "archive/evn/1465/9f86d081884c/1465.png", "width": 128, "height": 128, "size": 14210, "sha256": "9f86d081884c…", "of": "shipyard", "from": "PICT 5021" },
      "files": ["Arcade.rez"],
      "resources": { "shïp": 7, "wëap": 10, "…": 0 },
      "changes": { "added": { "shïp": 7 }, "replaced": { "spöb": 1 } },
      "source": { "ambrosia_id": 1465, "file": "1465_Arcade.zip", "size": 899938, "sha256": "5d41402abc4b…", "path": "archive/evn/1465/5d41402abc4b/1465_Arcade.zip", "kind": "zip", "holds": ["appledouble"] },
      "converted": { "from": "mac-resource-fork", "by": "evn-convert 0.1.0", "via": ["zip", "appledouble"] },
      "ambrosia": { "category": "Plugins", "size": "900.00 kB", "date": "2006/02/05", "rating": 2.0, "votes": 3, "downloads": 1858 },
      "unopened": [],
      "notes": []
    }
  ]
}
```

| Key | Meaning |
| --- | --- |
| `games` | the games whose archives were read |
| `summary` | counts of items: in all, `by_status`, `by_game` (status counts for each game), `by_category` (Nova's categories as they are, EV Override's and EV's as `evo/Plugins`, `ev/Cheats`...); `zips` (what was inside the zips); `left_out` (downloads left out on purpose, each with its `id`, `file` and `why`) |
| `id` | the item's id, always a string: its Ambrosia add-on number (the number the file name starts with; for a plug-in in parts, its first part's), or for an item without one, a slug of its name: lower case, each run of characters other than ASCII letters and digits turned into `-`, none at either end, `item-` in front when it has no letter, and `-2`, `-3`... on a later item with the same slug (`Teacup TC` becomes `teacup-tc`). Such an item has no `source.ambrosia_id`. |
| `name`, `description`, `author` | from the saved index page where it lists the download; otherwise the file name. `author` is left out where the page says *Anonymous*. EV Override's page names an add-on by its file name, so its archive extensions (`.sit`, `.sea`, `.hqx`...) are cut off ("KICKING SHIP.sit" is `KICKING SHIP`). Escape Velocity's add-ons have no page: the name is the file's, without its extensions and add-on number, with `_` as a space (`1036_ShipsGalore 1.12.sit` is `ShipsGalore 1.12`). |
| `game` | the game it's for: `EV Nova`, `EV Override` or `Escape Velocity`. It's the archive's game, except where the Finder type of every plug-in in it says another (section 3): then it's that game, and `filed_with` names the archive's. |
| `filed_with` | only on an item found in another game's archive than its own: that archive's game. Two do: 1022 and 1054, in EV's archive but plug-ins for EV Override. Its original's address still uses its own game (`archive/evo/...`). |
| `file`, `size`, `sha256` | the `.evn`'s name, size and SHA-256: for `converted`, and for a `page` (a guide) that holds Nova's game data. The converter writes it to `<category>/<file>` beside `index.json`. A utility (`asis`) never has one, nor `files`, `resources`, `changes` or `converted`: the tools stay as they were, even those holding game data. Nor does a guide whose download holds none of Nova's 23 data types (its own dialogs, templates or pictures don't count). |
| `path` | where ours is offered: its address under `https://files.evedit.net/`, `archive/<game>/<id>/<first 12 hex digits of sha256>/<file>`, where `<game>` is `evn`, `evo` or `ev` (the item's `game`). In the name, each character other than an ASCII letter, a digit, `.`, `-` or `_` becomes `_`; the download is still saved as `file`. Left out where there's no file of ours (above), and for EV Classic for Nova (1584) and EV Override for Nova (1590), which EVN-Native plays as games of their own from their newer 1.1.6 builds: their `.evn` is made but not offered, so they offer only their originals, stay `tc`, and say so in a note. A guide offered with a program beside its data gets a note to check the data isn't the tool's own. |
| `picture` | its picture in the library, made from graphics it brings itself, those it adds or that differ from the game's own (`crates/evn-convert/src/picture.rs`). It's one of its own ships, picked at random but always the same for the same download (the owner, 2026-12-01: "a random ship that isn't normally in it"). Its ships are put in an order shuffled by `source.sha256`: first the ships the game doesn't have, then the ones it changes. Within each group the first ship with a shipyard picture (`PICT` 5000 + ship − 128) wins, and failing that the first with a sprite of its own (its `shän`'s base image, the first frame, pointing north). Failing any ship: a planet or station sprite, then an outfit's picture (`PICT` 6000 + outfit − 128), then a ship's target picture (`PICT` 3000 + ship − 128). Its transparent edges are cut off. Pictures smaller than 16 pixels on a side, or of one colour, don't count. It's made to fit within 128 × 128 (an average of the pixels under each new one), never enlarged, and written as a PNG to `pictures/<file>` beside `index.json`. Keys: `file` (`<id>.png`), `path` (its address, as for `path` above, with the PNG's own SHA-256), `width`, `height`, `size`, `sha256`, `of` (`shipyard`, `ship`, `planet`, `outfit` or `target`) and `from` (the resource, such as `PICT 5021`). It's only made where there's an `.evn` of ours, offered or not, and left out when the plug-in brings no graphics of its own. QuickTime-compressed pictures are read too (Photo JPEG, Animation, Graphics, Video, Planar RGB, uncompressed, TIFF and GIF: `crates/evfiles/src/quicktime.rs`), and so is a picture drawn only with rectangles and ovals. An EV or EV Override plug-in (`ported` or `needs-port`) gets one from its own resources as they were, the same way, by their own numbering, against its TC's `Nova Files` (*EV Classic for Nova* or *EV Override for Nova*): its ships are those with a `shïp` 128 or above, a ship sprite (`spïn` 128–191) or a shipyard picture (`PICT` 5000–5063); for each, the shipyard picture, then the sprite its `spïn` names (a `PICT` sheet and mask, first frame); then a planet or station sprite (`spïn` 300–363); then an outfit picture (`PICT` 6000–6399, but not 6100, the outfit menu's). |
| `source.file`, `source.size`, `source.sha256` | the original download as Ambrosia served it: its name, size and SHA-256. For a download that was a folder, the zip made of it (`source.zipped`). |
| `source.zipped` | `true` when the original is a zip the converter made, written to `originals/<category>/<source.file>` beside `index.json`: for a download that was a folder, `<folder name>.zip` of its files (paths inside the folder, sorted, without the Finder's `.DS_Store`); for a plug-in in parts, `<first part's name without "part N">.zip` of the parts' downloads, in order. Each file is stored (not compressed), so it's byte for byte, and dated by its modification time in UTC; made again, the zip has the same SHA-256. Left out otherwise. |
| `source.parts` | for a plug-in in parts: each part's download, in order, with its `ambrosia_id`, `name`, `file`, `size`, `sha256`, `kind` and the index page's `ambrosia` figures. The item's own `ambrosia` adds up their downloads and votes, weights their ratings by votes, and gives the latest date. |
| `source.path` | where the original is offered, byte for byte, at the same kind of address (with `source.sha256` and `source.file`). Left out when it holds nothing: an empty file; an archive holding only empty files (lost forks); a stand-in (EV-Edit's eight-byte data fork without its resource fork, or a saved web page that only sends you elsewhere). An original that's real but can't be read or opened is still offered: it may open on an old Mac. |
| `resources` | resources by type, over all its `.rez` files (for `needs-port`, over its plug-ins as they are; for `ported`, as ported) |
| `changes` | against the game's own `Nova Files` (for `ported`, its TC's), when the converter is given them: resources it adds and resources it replaces, by type |
| `source.kind` | what the download is: `zip`, `binhex`, `macbinary`, `stuffit5`, `rez`, `folder`, `empty`, `other`..., or `parts` for a plug-in in parts |
| `source.holds` | what was found inside: `rez`, `appledouble` (Mac forks kept as `._` files), `nested-archive` (another Mac archive inside), `lost-fork` |
| `ambrosia` | the saved index page's own figures for it, as they were |
| `unopened` | archives inside that weren't opened, each with its path, kind, size and why |
| `notes` | anything worth a person's look: repairs, duplicates left out, lost forks, programs left out |

**Statuses** in `index.json`:

| Status | Meaning |
| --- | --- |
| `converted` | an `.evn` was made: the format changed, nothing else |
| `page` | a guide (`Guides/`), read in the library from its original. With game data in it, it also has an `.evn` of ours, offered as the extra download. |
| `asis` | a utility (`Utilities/`), kept as it was downloaded, for history: only its original, never a file of ours |
| `missing` | nothing to convert (for a guide or utility, nothing to keep): the download is empty, every plug-in in it lost its resource fork, it's only a stand-in (a saved page that sends you elsewhere), or it isn't what its name says (a broken download). Look for an intact copy. |
| `needs-unar` | it's in a StuffIt, Compact Pro, RAR, 7-Zip or disk-image archive, and `unar` wasn't there when the converter ran |
| `ported` | an EV or EV Override plug-in, ported onto the Nova engine for its TC (section 8): an `.ev` or `.evo` was made, offered like a `converted` item's `.evn`. Notes starting `ported:` say what was rewritten and what was left out. |
| `needs-port` | an EV or EV Override plug-in the converter couldn't port, as it wasn't given its TC's `Nova Files` (`--ev-files`, `--evo-files`), or a download in Nova's archive that holds only such plug-ins (none today). Its original is offered (`source.path`), with `resources` and `picture`, but no file of ours: no `file`, `path`, `files`, `changes` or `converted`. |
| `unsupported` | an archive that didn't open: part of a split archive, an encrypted zip entry, or one `unar` failed on (damaged, password-protected, a StuffIt X it can't parse, a disk image). `unopened[].why` gives the reason, in `unar`'s words where it tried. |
| `not-a-plugin` | nothing for the game: pictures, a pilot, a program outside `Utilities/` |
| `error` | the converter failed on it; the notes say why |

`tested` (above) comes later, from the boot check. A guide or utility is `page` or `asis` whatever is in it (also when its archive didn't open), unless it's `missing`, or `error` or `needs-unar` (the converter's trouble, not the item's).

**`porting.json`,** beside `index.json`, is how far each game's add-ons have got, for the tracker on evedit.net (the owner, 2026-12-01: "a tracker to porting/converting plugins to work with nova engine and the TC's for EV/EVO"). The converter counts it from `index.json` at the end of each run; `evn-convert --porting <output>` makes it again from an output's `index.json` (`crates/evn-convert/src/porting.rs`).

```json
{
  "format": 1,
  "updated": "2026-12-01T21:48:17Z",
  "archives": [
    { "game": "EV Nova", "target": "evn", "from": "Ambrosia's EV Nova add-ons", "files": 1195,
      "converted": 961, "ported": 0, "tested": 0, "missing": 24, "failed": 27, "skipped": 183, "todo": 0 },
    { "game": "Escape Velocity", "target": "ev", "from": "Ambrosia's EV add-ons", "files": 521, "...": 0 },
    { "game": "EV Override", "target": "evo", "from": "Ambrosia's EV Override add-ons", "files": 237, "...": 0 }
  ],
  "failed": [{ "game": "EV Nova", "target": "evn", "file": "1201_Cloak_Guns.sitx", "why": "A StuffIt X archive that ends early (cut short)." }]
}
```

Each item counts under its own `game` (so 1022 and 1054, filed with EV's, are EV Override's), and an archive's counts add up to its `files`; the downloads left out on purpose (`summary.left_out`) aren't counted. `updated` is when it was made, in UTC.

| Count | The items' statuses |
| --- | --- |
| `converted`, `ported`, `tested`, `missing` | the same |
| `failed` | `unsupported` and `error`: the converter couldn't make it. Each is in the `failed` list, with its download (`source.file`) and why, in one line: the first archive in it that didn't open, or for `error` the converter's last note. |
| `skipped` | `asis`, `page` and `not-a-plugin`: not a plug-in (a utility or guide kept as it is, pictures, a pilot, or nothing the game uses) |
| `todo` | `needs-port` and `needs-unar`: not reached yet |

**`tc.json`,** at the top of a TC's folder or zip, names the TC and its extension:

```json
{ "format": 1, "name": "EV Override for Nova", "version": "1.1.6", "extension": "evo" }
```

## 7. Media formats (outline)

To be filled in from the sources listed in section 9:
- **`rlëD` and `rlë8`:** Nova's sprites. Run-length-encoded frames, 16-bit and 8-bit. A `spïn` names the sprite resource and its frame size and grid. Nova's own range from 528 bytes to 2.2 MB.
- **`PICT`:** QuickDraw pictures (landscapes, shipyard and target pictures, interface art). Nova's own run to 1.7 MB.
- **`snd `:** Sound Manager sounds, sampled. Format 1 or 2 headers, then the samples.
- **`cicn`, `ppat`:** colour icons and pixel patterns.
- **`STR#`, `STR `:** string lists and single strings, as Pascal strings.

## 8. EV and EV Override

EV and EV Override plug-ins work the same way as Nova's: resources, replaced by type and ID. Their records are laid out differently, and Nova added types they don't have. To play them on the Nova engine, the converter ports them (`crates/evfiles/src/port.rs`) onto the TC made from their game, *EV Classic for Nova* or *EV Override for Nova* 1.1.6, and they become `.ev` and `.evo` files (section 6), status `ported`. The porter is our own (the owner, 2026-12-01), not built on SpacePort's code. It needs the TC's `Nova Files` (`--ev-files`, `--evo-files`); without them, plug-ins stay `needs-port`.

**How.** Each record is rewritten in Nova's layout ([plugin-types-nova.md](plugin-types-nova.md)) from EV Override's, as its Bible gives it. EV's records are the same fields, fewer of them; a field past the end of a record keeps the value it would have had. How each field and ID maps onto Nova's was read off the two TCs, by comparing their records with the originals they were made from. `cargo run -p evfiles --example port_check` measures it: ported over the archive, the records that replace the TCs' own agree with them in more than 99% of their words for every type but weapons (98%), and sprites made from the original art agree pixel for pixel (99% of EV's). The differences are where the TCs' makers tuned a value by hand (a ship's shield recharge or slots, a weapon's damage, a few government flags), and there the porter gives the systematic value.

A record that replaces one of the TC's starts from the TC's record, so it keeps what EV and EV Override don't have: Nova's extra fields, colours, and names it gives no strings for. A new record starts from the values the TCs give theirs. Later files of a plug-in win where two hold the same type and ID, as the game loaded them.

**IDs** stay the same, except:

| EV and EV Override | Nova, in the TCs |
| --- | --- |
| `shïp` 191, the forklift | `shïp` 895 |
| `përs` 638 | `përs` 1150 |
| `dësc` 2000–2063 and 2100–2163 | `dësc` 13000–13063 and 14000–14063 |
| `spïn` 128–191 (ships' sprites) | the ship's `shän` |
| `spïn` 200–263 (weapons') | `spïn` 3000–3063 |
| `spïn` 300–363 (planets' and stations') | `spïn` 1000–1063 |
| `PICT` 6300–6327 (outfit pictures past the menu's) | `PICT` 6100–6127 |
| `PICT` 5100–5299 and 6100–6299 (the shipyard's and outfitter's menu pictures) | left out |

**Records.** The main rules, by type (the code has them field by field):

| Type | Ported |
| --- | --- |
| `shïp` | Speed, acceleration and turn rate scaled to Nova's units; shield recharge becomes Nova's (15 × shields ÷ EV's rate). The availability bit becomes a test expression. Tech 9999 and up (EV Override's 32767) is never sold or hired. Flag 0x0080 (unguided shots from either side, `ShotXOffset`) becomes the gun exit points in its `shän`. |
| `wëap` | Reload and duration ×2/3 and speed ×3/2, except beams'. Guidance, ammunition, explosions, beam colours and what jams a seeker moved to Nova's fields and values. Flag 0x0020 makes a shot a decoy for missiles in EV and EV Override; Nova has no decoys, and its 0x0020 is "passes through shields", so the flag is cleared and the shot is a plain one. EV Override's 0x0080 ("ignores the ship's weapon offset") is cleared too: Nova has no such offset, and its 0x0080 is "can't be targeted by point defense". |
| `oütf` | EV's two modifiers become Nova's four, where jamming splits by type (more than four are left out); one that sets a mission bit goes into the purchase expression. Tech 32767 becomes 32766, and tech 9999 and up is never offered. EV Override's turrets are marked as guns too, as *EV Override for Nova* does. |
| `mïsn` | Mission bits become test and set expressions. Pay codes: −10128… (clean a legal record) and −40001… (lose a share of cash) as Nova has them; −20128… (an item on success) and −30128… (an item at the start, taken back on failure or abort when flag 0x0020 says so) become pay 0 with `gN` and `dN` in the expressions. Flag 0x0020 means "fails if scanned" in Nova and comes from `FailIfScan`; EV Override's 0x1000 ("critical") has no match and goes. Cargo quantities of −2 and less are scaled. |
| `gövt` | Flags, classes and allies as they are; EV Override's `InherentJam` 0x0100 sets flag 0x0080, as the TC does. The TCs gave scan masks only to governments their own missions scan for: a government a plug-in's missions scan for gets a bit no TC government uses, and the TC's record comes with it when the plug-in has none. |
| `sÿst`, `spöb`, `düde`, `përs`, `flët`, `öops`, `nëbu`, `jünk` | Fields carried over to Nova's places; mission bits as expressions. `düde` ships' mission bits are left out (Nova's dudes have none). A `düde`'s `InfoTypes` (what hailing its ships tells you) is added decimal values in EV and EV Override (1000 good prices, 2000 disaster news, 4xxx the advice in `STR#` 7500 + xxx) and the same as hex bits in Nova (0x1000, 0x2000, 0x4000 + xxx), as the TCs' makers wrote the few they set; −1 and 0 keep the TC's value (mostly 0x8000, the government's own hails). |
| `dësc` | The text, with the trailer Nova adds (no graphic, no movie, no flags). EV Override's `dëqt` of the same ID, a movie for the text, goes into the trailer: its name is the movie's file (with `.mov` added when it lacks it, as the converter names the file), and its flags 0 (before the text) and 1 (after) are Nova's 0 and 0x0001. Nova has no "instead of the text" (2), so that one plays before it. A `dëqt` whose text the plug-in doesn't have goes with the TC's `dësc`, or with one that has no text. A `dëqt` with no name plays nothing and is left out. |
| `yëä®` | EV Override's 128 is what a new pilot's year adds to 1998 (its own 150 is the TC's 2148). Another offset comes out as the TC's `chär` 128 with that `StartYear`. EV never read `yëä®`, so EV plug-ins' are left out. |
| `shän` | Made from the ship's `spïn` and `shïp`: the sprite, and exit points for guns (the nose, or either side for 0x0080), turrets (`TurretYDisp`), and the rest (the nose). |
| `ïntf` | EV and EV Override had none: they drew the status panel's radar, bars and boxes at fixed places on their 144 × 480 panel (`PICT` 128), where Nova places them by `ïntf` 128, which the TCs lay out for their own 194 × 548 panel. A plug-in with a panel of its own (`PICT` 128 of 140–160 × 478–486; makers' panels are a few pixels either way) gets an `ïntf` 128: the TC's colours, font and background, with the radar (4, 5, 138, 139), shield (154, 59, 160, 134), fuel (170, 59, 176, 134), navigation (191, 5, 227, 139), weapon (236, 5, 254, 139), target (263, 5, 378, 139) and cargo (387, 5, 476, 139) where EV drew them (top, left, bottom, right; measured on 16 plug-ins' panels, which all agree), and no armor bar: EV had none, and an empty rect hides Nova's. Each file with a panel gets one, as some plug-ins are a choice of panels, one to a file. |

**Sprites.** A ship's, weapon's or planet's sprite is a `PICT` sheet with a mask `PICT`, named by its `spïn`. Each becomes an `rlëD` with the sheet's ID, cut into frames by the `spïn`'s size and grid, so it takes the place of the TC's own. Nearly all the plug-ins' masks are white where the sprite shows (QuickDraw's own are black there), and the porter reads them that way unless black showing fits the sheet better on all three counts: it shows more of what differs from black, and more of what differs from the colour most of the sheet's edge has (some planets are drawn on white), and what white would show is more nearly one colour, as a background is. Any one count alone misreads some sheets: a white margin round a black sheet, or a background of grey noise or near black. A mask that's one shade inside every frame (one is a blank rectangle with a border) marks nothing out and counts as none. A mask that's the sheet's own picture again (two plug-ins name it, or a copy, as the mask) marks out the sprite from its black background, which is made see-through (allowing for a JPEG's noise in the black). Without a mask of the plug-in's own, a sheet takes the TC's sprite's see-through parts when the frames match, and otherwise black is see-through.

What's read: version 1 and 2 pictures; their bitmaps and pixel maps; QuickTime-compressed images (opcode 0x8200) in Photo JPEG (`jpeg`, decoded by the `zune-jpeg` crate), Animation (`rle `, 1 to 32 bits), Graphics (`smc `), Video (`rpza`), Planar RGB (`8BPS`), uncompressed (`raw `), TIFF (`tiff`, uncompressed or PackBits) and GIF (`gif `, decoded by the `gif` crate), without the message QuickTime leaves after them for readers that lack it ("QuickTime and a … decompressor are needed to see this picture"); Photoshop's uncompressed QuickTime pictures (0x8201: a matte, passed over, then an ordinary pixel map); and, in a picture with none of those, rectangles and ovals painted, framed, erased, inverted or filled, with the picture's colours, patterns, pen size, origin and clip rectangle, as some masks are drawn (where there are pixels, shapes are backgrounds and borders, and are passed over). A picture that stops where an opcode would start has only lost its end marker, and ends there.

Many plug-ins' `spïn`s declare frames that don't fit their sheet (a size or count of 0 or 1000, or a size out of date). The porter then cuts the sheet as it plainly is: by the declared count across and down if the sheet divides into it (at least 4 pixels a frame), else by the declared size if the sheet divides into that, else a ship's or weapon's sheet into EV's 6×6 if it divides, else the whole sheet as one frame. The corrected size and count go into the ported `spïn` or `shän`, and a note says what was declared and what was taken. Sheets that still don't read stay `PICT`s, which Nova doesn't draw as sprites, so the TC's sprite with that ID, if any, stays (the note says "kept as a `PICT`").

A sprite the plug-in doesn't bring has to be the TC's, and fit it: the game stops when it draws a sprite whose sheet isn't there ("Error loading spïn resource from PICT", then an assertion in `Sprite.c`), and crashes when frames run past the sheet's. Every ported `spïn` and `shän` is checked against the sheets in the plug-in and the TC (its `rlëD`s, and the `PICT`s its own sprites use; its other `PICT`s, such as outfit pictures, aren't sheets):
- **Its sheet is nowhere.** Plug-ins name the original game's sheets, which the TCs turned into others, another plug-in's, or junk in a slot nothing used. One that says what the TC's own record says stays (the TC has the same). One that would replace a TC record is left out, so the TC's stays. One nothing uses is left out: a `shän` without a ship, a planet's, weapon's or explosion's `spïn` that no `spöb`, `wëap` or `bööm` names, or one outside Nova's own numbers. Each has a note. The rest stay with a note starting "sprites missing:", which marks the plug-in as one the game can stop on.
- **Its sheet is the TC's `rlëD`, but its frames aren't the sheet's** (another size, or more of them than the sheet has): it takes the TC's own record's frames where that record names the same sheet, else the sheet's size, and its frame count as a square grid if it is one; a note says what changed.

**Pictures the game can't draw** are drawn again the way Nova's own are: a version 2 picture framed at 0,0 with one 32-bit `DirectBitsRect`, packed a component at a time (packType 4); what nothing covered is black. The note lists each one, starting "pictures drawn again as Nova's own are". There are three kinds:
- **Framed above or left of 0,0.** Drawing programs often left a border's pixel at -1,-1, and two Star Trek plug-ins' status bars start at -122. The game crashes on drawing any of these (a bus error in its picture code), whatever the depth. A frame elsewhere, such as at 100,100, draws as it should.
- **QuickTime-compressed** (opcode 0x8200, or Photoshop's 0x8201). The game draws these only through QuickTime, which the runtime doesn't have.
- **In bands.** A large picture is often cut into bands of rows, each a pixel map of its own, under one clip region for the whole picture. The game's picture code crashes on most pixel maps drawn into a band 8 or more rows shorter than the clip region (as cut to the frame): 883's title screen stopped the game on entering the menu. One clip region per band, or one band, draws fine; drawing it again as one is what the porter does.

A picture of any of these kinds that doesn't read stays as it is, with a note.

**A new pilot.** Five ports rebuild their TC's starting system so that the game won't open a pilot from before them: EV Classic for Nova's sample pilot stays at "No Pilot File Loaded", and a new pilot plays (654, 749, 817, 942 and 1095, found by booting each port with that pilot; `NEW_PILOT` in `crates/evn-convert/src/main.rs`). Their items have the note "Start a new pilot: this plug-in rebuilds the starting system, so the game won't open a pilot from before it". Other ports change the starting system too and open the pilot, so it isn't worked out from the records.

A **clip region that runs past the picture's frame** is cut to the frame (the two rectangles' overlap), as Nova's own pictures and the TCs' have them; the rest of the picture stays as it was, byte for byte. A clip past the frame doesn't crash the game by itself: the EV title picture once put down to one (883's) still crashed with its clip cut, because it is in bands (above). Cutting it does no harm and makes the clip match the frame, as in Nova's own pictures, so it stays. A note lists them, starting "pictures' clip regions cut to their frames". A clip after an `Origin` opcode, which moves the picture's coordinates, is left as it is.

**Strings.** EV and EV Override keep names in string lists (`STR#`, an entry per item from ID 128), and plug-ins change them a string at a time with patches (`STR `, from an ID per entry: the Bible's appendix III). Nova keeps names in the records, and has no patches.

Names go into the records:

| Names | List | Patches | Nova |
| --- | --- | --- | --- |
| outfit, lowercase, plural | 5000, 5004, 5005 | 3000, 3200, 3400 | the `oütf`'s names |
| shipyard, long, comm dialog | 5001, 5002, 5006 | 3600, 3700, 3800 | the `shïp`'s short, long and comm names |
| comm dialog, independent ships | 6002 | 3900 | a new ship's comm name, when it has no other |
| government, comm dialog and target display | 6001, 6000 | 4200, 4000 | the `gövt`'s |
| jünk, lowercase and abbreviated | 4006, 4005 | 8200, 8000 | the `jünk`'s |

A record the plug-in has takes its patch, else its list's entry. One of the TC's records the plug-in doesn't have is renamed by a patch only: a list a plug-in carries is mostly a copy of the original game's, which the TCs changed in places on purpose. (EV's list 6001 lacks an entry, so from government 143 on each names the next one; the TC set it right, and an entry that's the TC's name for the next government is taken for the original's.) An entry that's only its item's ID (a placeholder), or has control characters (a list read past its end), is no name.

Other patches go into the list they change, which Nova and the TCs keep at the same ID: patch *first* + *k* is the list's entry *k*. The list starts from the plug-in's own, else the TC's.

| Strings | Patches | List |
| --- | --- | --- |
| message buoys | 1000–2500 | 1000 |
| hail quotes | 5000–5511 | 7101 |
| stellar types | 7000–7063 | 1100 |
| cargo names, lowercase, abbreviated | 9000, 9100, 9200 (64 each) | 4000, 4001, 4002 |
| base prices, status display abbreviations | 9300, 9400 (6 each) | 4004, 4003 |
| governments' greetings, ten each, independent ships first | 10000–11289 | 6999, then 7000 + government − 128 |
| `përs` comm quotes | 12000–12511 | 7100 |

As Nova replaces a list whole, two plug-ins that patch the same list no longer combine as they did in EV: the one loaded last wins.

**Left out**, with a note on the item (`ported: …`):
- disaster news (list 8102, patches 6000–6127): Nova's disasters have none, and the TCs made EV's into `crön` events, which the porter doesn't make
- sprite sheets and masks that don't read, such as QuickTime images in a codec not listed above (kept as `PICT`s)
- `düde` ships' mission bits
- more jamming than Nova's three extra functions hold
- resources Nova has no use for (the note lists them by type), and a plug-in file left with nothing once ported

## 9. Which game a file is for

| What you have | How to tell |
| --- | --- |
| A Mac original | its Finder type (section 3): `Npïf` Nova, `Opïf` EV Override, `Mpïf` EV |
| A `.rez` file | nothing in the file says. It is Nova format; it may be for Nova or for a TC. |
| A Nova-format plug-in made for a TC | nothing in the file says. The archive's index, the folder it came from, or the person installing it has to say. |
| An EVN-Native file | its extension and `plugin.json`'s `game` |
| Any resources | Nova's data types have fixed sizes ([plugin-types-nova.md](plugin-types-nova.md)), so a record of the wrong size isn't Nova's layout |

That's why `plugin.json` exists: after conversion, nothing else in a plug-in records which game it's for.

## 10. Sources

- **ResForge** by Andrew Simmonds (andrews05), MIT: <https://github.com/andrews05/ResForge>. Its `.rez` reader and writer (`ResForge/Formats/RezFormat.swift`), its AppleDouble and MacBinary readers, and its Nova templates (`Plugins/Sources/NovaTools/Templates.rsrc`), which the field tables are generated from.
- **Burgerlib** by Olde Skuul, the origin of the `.rez` format: <https://github.com/Olde-Skuul/burgerlib> (`source/file/brrezfile.cpp`).
- **Inside Macintosh: More Macintosh Toolbox** (Apple, 1993), *Resource Manager*: the resource fork.
- **AppleSingle/AppleDouble Formats for Foreign Files** (Apple, 1990); **MacBinary II** and **III** (the MacBinary standards); **BinHex 4.0** (Yves Lempereur).
- **The Unarchiver** (`unar`), for StuffIt and Compact Pro: <https://theunarchiver.com>.
- **EV Nova Community Edition**, `src/paths.c`: how folders and plug-ins are found: <https://github.com/andrews05/EV-Nova-CE>.
- **SpacePort** (Michael Hewitt, Brian Norwood, andrews05), **Plug-in Converter** and **rleduce**: <https://andrews05.github.io/evstuff>.
- **The Nova Bible** (ATMOS), the game's own guide to every resource. Not copied here.
