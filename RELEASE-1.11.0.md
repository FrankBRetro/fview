# FView 1.11.0

Everything new since 1.8, the last release.

## STREX port (1.11)

- A STREX port, `FVIEW.1`: scripts open pictures, resize, reduce, count
  colours, share one palette and remap onto it or a .PAL file, save as
  IMG and export to IMG or PDF. Long jobs answer when they are done, so
  FView stays usable meanwhile. Needs STREX's `REXXD.PRG` under MiNT,
  MagiC or Geneva; otherwise there is no port. Not in the PC GEM version.
- `STREX\`: example scripts.

## PDF text

- Text in PDFs is sized to fill the width the PDF gives it, so lines no
  longer run into each other or come out tiny; a PDF's serif or sans
  font falls back to another proportional GDOS font when the family
  isn't there, rather than the system font.

## PC GEM (1.9)

- FView and FConv for PC GEM (FreeGEM / OpenGEM on DOS): pictures on 16
  and 256 colour screens, XGDOS fonts when XGDOS is loaded.

## Other changes (1.9, 1.10)

- Fit to window shrinks the window to the picture.
- Share one palette: the pictures are redrawn together when the new
  palette is ready; only selectable with two pictures or more open.
- A picture's palette is set before it is first drawn, and stays while
  FView's own alerts and dialogs are up.
- About boxes: "(c) 2026 Francis C Bullen".
