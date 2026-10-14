Lucide icons used by Qiewer's native UI
====================================

The original SVG files are from https://github.com/lucide-icons/lucide.
New native toolbar/editor icons were imported from commit
`dab294f313897bacaa968b725b3259fa37c17bd1`; `columns-2.svg` and `copy-x.svg`
were already bundled for the running-image actions.

Keep the ISC and Feather MIT notices in `LICENSE` with redistributed assets.
The checked-in `paths.inc` is derived from the SVGs by
`python tools/generate_lucide_icon_paths.py` (development dependency: fontTools).
It contains immutable 24-unit move/line/cubic/close commands. Runtime drawing
uses `src/ui/lucide_icons.h`; no SVG parser, network request or font dependency
is needed by the application.
