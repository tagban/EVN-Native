# Notice

EVN-Native is MIT-licensed (`LICENSE`).

## Where the code comes from

EVN-Native is derived from **xi-on-mac** by rubymatrix, <https://github.com/rubymatrix/xi-on-mac>. It is used with its
author's permission and under its MIT license, whose copyright line `LICENSE` keeps. The code came here by way of
ffxi-native and xivlegacy-launcher, both by this project's author:
- the recompiler (`crates/recomp/`)
- the discovery pipeline (`discovery/`)
- the base of the runtime (`runtime/`)

## Third-party parts

| Part | Author | License |
| --- | --- | --- |
| `third_party/stb/stb_truetype.h` | Sean Barrett | public domain, or MIT |
| DejaVu fonts in `third_party/fonts/` | the DejaVu authors, after Bitstream Vera | Bitstream Vera license, with DejaVu's changes in the public domain (`DejaVu-LICENSE.txt`) |
| Tinos fonts in `third_party/fonts/` | The Tinos Project Authors | SIL Open Font License 1.1 (`Tinos-OFL.txt`) |
| SDL3, linked from the system | Sam Lantinga and contributors | zlib license |

The fonts are compiled into the engine unchanged. `third_party/fonts/README.md` lists their sources and checksums.

## The game

Escape Velocity Nova was made by ATMOS and published by Ambrosia Software. Its Windows fixes come from EV Nova
Community Edition by andrews05 and FunkyFr3sh, <https://github.com/andrews05/EV-Nova-CE>.

This project is not affiliated with or endorsed by any of them. It holds none of the game's code or data, and none of
Community Edition's. Each player's copy of the game is translated and built on their own machine from their own
download of Community Edition.
