# Third-party code

| Folder | Project | Version | Licence |
|---|---|---|---|
| `microtex/` | [MicroTeX](https://github.com/NanoMichael/MicroTeX) (LaTeX math rendering) | master at `0e3707f` | MIT (`microtex/LICENSE`); fonts under `microtex/res/fonts/licences/` and the `LICENSE` files beside them |
| `tinyxml2/` | [TinyXML-2](https://github.com/leethomason/tinyxml2), needed by MicroTeX | 11.0.0 | zlib (`tinyxml2/LICENSE.txt`) |

MicroTeX is trimmed to its sources, its Qt backend and its resources. One change:
`microtex/src/platform/qt/graphic_qt.cpp` `Graphics2D_qt::drawText` draws glyphs at a
thousand times the size under a thousandth of the scale, because Qt 6 drops glyphs from the
one-unit fonts MicroTeX draws with.
