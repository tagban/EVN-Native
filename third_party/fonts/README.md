# Built-in fonts

These open fonts are compiled into the engine (`runtime/portable/fonts.c`, with `#embed`). They answer the font names
that EV Nova and its data use, so the game looks the same on every platform and needs no fonts installed. A font that
a plug-in or total conversion brings, in `Nova Plug-ins` or `Nova Files`, still comes first.

| File | Answers | From |
| --- | --- | --- |
| `DejaVuSans.ttf`, `DejaVuSans-Bold.ttf` | Geneva (the game's text), Helvetica, Arial, Verdana, Lucida Grande, Tahoma, MS Sans Serif, System | DejaVu 2.37 |
| `DejaVuSansCondensed-Bold.ttf` | Charcoal (Nova's buttons), Chicago | DejaVu 2.37 |
| `Tinos-Regular.ttf`, `Tinos-Bold.ttf` | Times (the game's titles), Times New Roman, New York, Palatino | Tinos 1.340 |
| `DejaVuSansMono.ttf` | Monaco, Courier, Courier New | DejaVu 2.37 |

DejaVu Sans is close to Geneva and Verdana, and stays readable at the 9-point size the game uses most. Tinos has the
same character widths as Times New Roman, the font Nova on Windows used for Times.

## Sources

- **DejaVu 2.37:** `dejavu-fonts-ttf-2.37.zip` from <https://github.com/dejavu-fonts/dejavu-fonts/releases/tag/version_2_37>.
  - The zip's SHA-256 is `7576310b219e04159d35ff61dd4a4ec4cdba4f35c00e002a136f00e96a908b0a`.
  - The four `ttf/` files are used unchanged.
  - License: `DejaVu-LICENSE.txt` (the Bitstream Vera license with DejaVu's changes in the public domain).
- **Tinos 1.340:** `ofl/tinos/Tinos-Regular.ttf` and `Tinos-Bold.ttf` from <https://github.com/google/fonts>.
  - SHA-256 `60a0e8ef…cb61` and `393269db…b06b`.
  - Used unchanged.
  - License: `Tinos-OFL.txt` (the SIL Open Font License 1.1).
