# FView 1.11 — GEM file viewer and FConv picture converter for TOS, MultiTOS, MiNT and MagiC

FView (`fview.prg`) starts with its menu bar and an **iconified main window**. Drop files
on it (or on any fview window) from the desktop, open them with **File ›
Open**, or pass them on the command line / via VA_START. Every file opens in
its own window.

| Pictures | Documents |
|---|---|
| GIF (87a/89a, interlace, transparency) | Plain text (Atari, Latin-1 or CP1252) |
| PNG (all depths, palette, alpha) | Unicode text (UTF-8, UTF-16 LE/BE with or without BOM) |
| IFF ILBM/PBM (1–8 planes, EHB, HAM6, HAM8, 24/32-bit deep, masks, Deluxe Paint ST VDAT compression) | Markdown (headings, emphasis, code, lists, quotes, rules, links, tables) |
| GEM IMG / XIMG (1–8 planes, 24-bit) | RTF with GDOS fonts: font table, sizes, colours, alignment, page width |
| JPEG (baseline and progressive) | PDF: text (GDOS fonts by family), lines, fills and images; compressed object streams |
| BMP / DIB (1, 4, 8, 16, 24, 32 bit; RLE4, RLE8; bit fields; alpha; top-down; OS/2 headers) | GEM metafiles (.GEM): lines, fills and VDI patterns, boxes, circles, ellipses, arcs, pies, text, placed IMG pictures (Easy-Draw, GEM Draw, Artline) |

**Atari ST pictures**

| Format | Files |
|---|---|
| Degas / Degas Elite | `.PI1` `.PI2` `.PI3` (plain, incl. Elite's 32066-byte files and taller low-res sizes), `.PC1` `.PC2` `.PC3` (compressed) |
| NEOchrome | `.NEO`; NEOchrome Master's raster palettes from a `.RST` file of the same name, and its 640×400 pictures |
| Spectrum 512 | `.SPU` (plain), `.SPC` (compressed), `.SPS` (smooshed) |
| Photochrome | `.PCS`, including two-screen interlaced pictures (blended) |
| QuantumPaint | `.PBX`, all four modes (16 colours with palette changes, medium, 512 and 4096 colours), packed or plain |

Medium resolution pictures are shown with their tall pixels in proportion
(see *Pixel shape*). Multi-palette pictures are converted to true colour
and then dithered to the screen like any other picture.

## New in 1.11: STREX scripting

FView has a STREX port, `FVIEW.1`, so scripts (STREX is the Atari's ARexx)
can open pictures, use the picture tools on them and save them. It needs
STREX's `REXXD.PRG` under MiNT (MultiTOS, XaAES), MagiC or Geneva; on plain
TOS FView runs as before without a port, and `STREX=OFF` in the environment
turns it off anywhere. Not in the PC GEM version.

Loading and the picture tools run as jobs (in the background worker under
MiNT), so FView stays non-modal: those commands answer when the job is
done, and the script waits for them meanwhile. Commands work on the
script's window: the one `OPEN` made last, or `WINDOW n`, else the top one.
Return codes are ARexx's (0 done, 5 not possible now, 10 failed, 20
unknown); with `OPTIONS RESULTS`, `RESULT` has the answer.

| Command | What it does |
|---|---|
| `OPEN file` (or `IMPORT`) | opens any picture or document FView reads in a new window; answers when it is loaded. RESULT: the window's number |
| `WINDOW n` / `WINDOWS` | the script's window / RESULT `"n file;n file..."` |
| `INFO` | RESULT `"width height INDEXED\|RGB colours"` |
| `COUNT` | Count colours. RESULT `"real seen used"`: colours in the picture, on the screen, palette entries used |
| `RESIZE w [h] [SMOOTH]` | Resize; `w`/`h` in pixels or `50%`; without `h` in proportion. RESULT as `INFO` |
| `REDUCE n` | Reduce to `n` colours (2-256), dithered as the preferences say. RESULT as `INFO` |
| `SHARE ON\|OFF` | Share one palette between all pictures (palette screens); `ON` answers when the palette is made |
| `REMAP [file.PAL]` | maps the picture onto the shared palette (after `SHARE ON`) or onto a palette file's |
| `SAVE file [DITHERED]` | Save as IMG: the picture itself, or as shown on the screen |
| `SAVEPALETTE file` | the shared palette, or the picture's, as a .PAL file |
| `EXPORT file [IMG\|PDF] [ORIGINAL\|TRUE\|SCREEN\|MONO] [maxw maxh]` | converts the window's file as FConv does: IMG or PDF, in its own colours, true colour, the screen's or black and white, shrunk to fit if sizes are given |
| `ZOOM FIT\|REAL`, `ACTIVATE`, `CLOSE` | the window |
| `VERSION`, `QUIT` | |

Example scripts are in `strex/`: `FVSHRINK.REX` (a picture at half size
in 16 colours, as an IMG), `FVSHARE.REX` (pictures mapped onto one shared
palette, which is saved too) and `FVCOUNT.REX` (colour counts).

## New in 1.9

- **FView for PC GEM** (FreeGEM / OpenGEM on DOS, `pcgem/`): `FVIEW.APP` and
  `FCONV.APP`, 32-bit DJGPP programs with their own copy of the PC GEM layer.
  Pictures on 16 and 256 colour screens, GEM's own colours kept while a
  picture's palette is on, XGDOS fonts when XGDOS is loaded. See *FView for
  PC GEM* below.
- **Fit to window** shrinks the window to the picture, so there is no border
  beside it.
- **Share one palette**: while the shared palette is being made and the
  pictures dithered to it, the other pictures show white, then all of them
  are drawn at once with the new palette. It can only be turned on with two
  pictures or more open.
- A picture's palette is set before it is first drawn, and stays while one
  of FView's own alerts or dialogs is on top.

## Building

Needs the MiNT cross toolchain with mintlib and gemlib:

```
make                    # everything: release and log builds for every CPU
make release            # release builds only
make VARIANTS=000       # only the 68000 builds (or 030, 030fpu, 040, cf)
```

| Build | Folder | Runs on |
|---|---|---|
| 68000 | `release/`, `log/` | every Atari |
| 68030 | `release/030/`, `log/030/` | TT, Falcon, 68030 accelerators (no FPU needed) |
| 68030 + 68882 | `release/030fpu/`, `log/030fpu/` | machines with an FPU: TT, Falcon or accelerator with a 68882. The PDF and GEM metafile renderers do floating point, which this build runs on the FPU |
| 68040 | `release/040/`, `log/040/` | 68040 machines and accelerators with the full 68040 (built-in FPU; not a 68LC040) |
| ColdFire | `release/cf/`, `log/cf/` | FireBee (ColdFire V4e with FPU) |

Each folder holds `fview.prg`, `fconv.prg`, `fvwork.ttp` and the resource
files — **copy everything of one build into the same folder**
(`fvwork.ttp` is the MiNT background worker both programs use; without it
they still work, cooperatively). The log builds write `FVIEW.LOG` /
`FCONV.LOG` next to the program, see *Step log*. Do not build with
`-mshort`. PNG/JPEG decoding uses `stb_image.h` (public domain, included in
`src/`).

### Resource files and languages

Menus, dialogs, alerts and the other texts are in GEM resource files next
to the programs, one per language:

| Language | FView | FConv |
|---|---|---|
| English (needed: the fallback) | `fview.rsc` | `fconv.rsc` |
| German | `fviewde.rsc` | `fconvde.rsc` |
| French | `fviewfr.rsc` | `fconvfr.rsc` |
| Italian | `fviewit.rsc` | `fconvit.rsc` |
| Spanish | `fviewes.rsc` | `fconves.rsc` |
| Czech | `fviewcz.rsc` | `fconvcz.rsc` |

English is the default. Preferences › *Language* (EN DE FR IT ES CZ)
chooses another; it is used from the next start. FConv follows the
language chosen in FView (`FVIEW.INF`), unless `FCONV.INF` has a `lang=`
line of its own (0 English … 5 Czech). The Czech texts are written without
accents, because the Atari system font has no Czech letters.

The files are made by `rsc/mkrsc.py` (`make rsc`, needs `python3`) from
the texts in `rsc/lang/*.txt`, which is the place to correct or add a
translation; it also writes `src/fvrsc.h`, `src/fcrsc.h` and
`src/fvprefs.inc`. They are plain resource files that every TOS loads, and
the script refuses anything that could upset TOS 1.x–4.x or EmuTOS: files
over 32000 bytes (each is 5–12 KB), alerts over the TOS limits (5 lines of
32 characters, 3 buttons of 10, counting `%.30s` as 30 characters),
drop-down menus wider than 32 characters, longer than 20 items or bigger
than the AES's menu buffer (a quarter of a 640×200 screen), a menu bar
over 79 characters, dialogs that wouldn't fit a 640×200 or 640×400
desktop in a window (also with MagiC's wider check boxes), translations
whose `printf` codes differ from the English ones, and characters the
Atari character set doesn't have. `test/rscshow.py file.rsc out/` reads a
resource file the way `rsrc_load` does, reports overlapping objects and
draws the trees as PNG pictures (`--magic` for MagiC's check boxes).

## FView for PC GEM

`pcgem/` builds FView and FConv for PC GEM (FreeGEM / OpenGEM on DOS) with
DJGPP and John Elliott's GEM bindings:

```
make -C pcgem             # FVIEW.APP and FCONV.APP
make -C pcgem LOG=1       # log builds (FVIEW.LOG / FCONV.LOG), clean first
make -C pcgem install     # copy them to C:\FVIEW of the PC-GEM test setup
```

They need a DPMI host (`CWSDPMI.EXE` next to them, or one already loaded)
and run without a MiNT background worker, cooperatively. With
[XGDOS for PC GEM](https://github.com/FrankBRetro/xgdos) loaded they use its
fonts for text, RTF and PDF.

## FConv — picture converter

`fconv.prg` converts pictures to GEM IMG or PDF without showing them. It starts as
an icon (next to FView's); **drop pictures or whole folders on it** (or use
*File › Convert files...*, VA_START or the command line). Drops work both
the MultiTOS way (AP_DRAGDROP) and the AV way (VA_DRAGACCWIND, used by
Thing, Jinnee, TeraDesk and other AV desktops). As soon as something
arrives the icon opens into the log window. Every picture format FView
reads is accepted; other files are skipped (and listed in the log when
dropped on their own).

- **Format** menu: *GEM IMG files* or *PDF files* — a PDF is one page
  holding the picture at 72 dpi (non-square pixels kept in proportion),
  with its palette or as RGB, Flate compressed, so it opens in any PDF
  reader including FView. Then the depth: *Original depth* (the picture's own planes and palette,
  or 24-bit), *True colour* (24-bit), *Screen colours* (dithered to what the
  current screen mode shows — 16 or 256 colours, mono, or 24-bit on a true
  colour screen) or *Mono* (1 bit). *Fit to screen size* shrinks bigger
  pictures (not for original depth), *Replace existing files* overwrites
  instead of picking NAME1.IMG, NAME2.IMG..., *Include subfolders* for
  dropped folders. The source file is never overwritten.
- **Dither** menu: Floyd–Steinberg, Atkinson, ordered or none, serpentine,
  smooth shrink, and a palette per picture or the system palette.
- *File › Destination folder...* sets where the IMG files go (asked for on
  the first conversion otherwise). Settings are kept in `FCONV.INF` next to
  the program.
- While it works a non-modal dialog shows a bar for all files and one for
  the current file (reading, dithering, writing) with **Cancel**; the other
  windows stay usable. Under MiNT each file is converted by its own
  `fvwork.ttp` at nice 19.
- Open the icon to see the **log**: every file converted with the time it
  took, failures and a summary per batch (scrollable, last 200 lines). The
  same lines are appended to `FCONV.TXT` in the destination folder.

## Using it

| Key | Action |
|---|---|
| ^O / ^U / ^Q | Open, close window, quit |
| ^S / Shift+^S | Save as IMG at original depth / as shown (dithered) |
| ^P | Print (GDOS), with progress and Cancel |
| ^D | Duplicate the picture into a new window |
| ^T | Dithering window for the top picture |
| ^K / ^R | Reduce colours / resize to a pixel size |
| ^I | Count colours (real and as seen) |
| ^L / Shift+^L | Load / save a palette |
| ^G | Share one palette between all pictures (on/off) |
| ^1 / ^2, double-click | Real size (PDF: 100%) / fit to window (PDF: fit width) |
| `+` / `-` | PDF zoom in / out (50% to 400%) |
| ^B / ^N, Clr/Home, Shift+Clr/Home | PDF previous / next / first / last page |
| Arrows, Shift+arrows, Space | Scroll by line / page |
| ^W | Cycle windows |
| ^E | Preferences |
| Help | About |

- **Loading**: while a window loads, re-renders, saves or prints, a small
  non-modal progress dialog of its own (bar, status, Cancel) sits over it;
  it uses the AES 3D look (sunken bar, 3D button) on TOS 4 / AES 3.40 and
  later. Everything stays usable meanwhile: the document window can be
  moved, sized or closed, other files opened. The busy bee appears only
  while the pointer is over a busy fview document window; fview never
  changes the pointer anywhere else. (If the AES has no window to spare,
  the progress panel is drawn inside the document window instead.)
- **MagiC**: recognised by its `MagX` cookie. Dialogs use MagiC's own
  check boxes and round radio buttons (also on XaAES, or any AES that
  reports them through `appl_getinfo`), with MagiC's spacing; other AESes
  keep the buttons that go black when selected. FView asks for `AP_TERM`
  so MagiC can shut it down cleanly, and handles the backdrop button
  (`WM_BOTTOMED`) in every window. Jobs run cooperatively, as on plain TOS.
- **Nothing waits for an answer**: alerts and the Reduce colours / Resize
  dialogs are windows of their own, like the Preferences and Dithering
  windows, so pictures keep loading, printing carries on and windows can
  be moved while a question is open. Return chooses the default button,
  Undo or Esc the cancelling one, the window's closer cancels too; Tab and
  the cursor keys move between number fields. Several can be open at once
  (one Resize dialog per picture, say), and a picture's dialogs and
  questions close with it. Only when the AES has no window left does an
  alert fall back to the AES's own (modal) one. The file selector is the
  AES's (or its replacement's) and stays modal.
- **Long file names**: FView and FConv tell an AES 4 (or MagiC) that
  they take long names from the file selector (`shel_write` 9 with
  `0x0101`, never on older AESes: TOS 1.04 and 2.06 would try to start a
  program from it on quitting), and every file selector buffer is 256
  bytes. Names they make themselves — the suggested `.IMG` and `.PAL`
  names, FConv's output files — keep the source's long name (spaces,
  several dots and all) where the destination drive takes long names
  (`Dpathconf` mode 3), with the extension in the same case, and are
  proper 8.3 names on a TOS drive (`My_first.IMG`), never `LONGNA~1`
  ones. FConv reads folders with `Dopendir`/`Dreaddir` wherever there is
  one (MiNT, MagiC) and with `Fsfirst`/`Fsnext` on plain TOS. Names from
  the command line come through `argv`, and names in `VA_START` and drag
  and drop may be quoted, so spaces are fine.
- **How many windows**: FView has no limit of its own; the AES decides.
  Plain TOS has 7 windows for all programs together, MagiC 16 unless
  `#_WND` in `MAGX.INF` sets more (up to 64), MultiTOS and XaAES as many
  as memory allows. So that the AES's windows go to documents first, a
  progress panel only gets a window of its own while at least one more
  window is free; otherwise it is drawn inside its document. If a
  document can't get a window, the panels of documents still loading move
  into those documents to make room.
- **MiNT**: with `U:\SHM` present, `fvwork.ttp` beside `fview.prg` and
  *MiNT workers* on, every load and re-render runs in its own `FVWORK`
  process (started with `Pexec` mode 100) at **nice 19**, so windows load
  concurrently while fview stays responsive. Results come back through
  shared memory, progress through a pipe. (`fork()` is not used: on
  machines without an MMU MiNT suspends the parent until a forked child
  exits.) The About box shows which mode is active. Under plain TOS (or with workers off) jobs run one at a
  time cooperatively, polling events so the desktop stays responsive.
- **Pixel shape**: pictures whose pixels weren't square are shown with
  their original proportions on the current screen mode. For Amiga IFF
  files the display mode (CAMG: lores/hires/superhires, interlace) and
  PAL or NTSC decide: a lores pixel is 10:11 on NTSC and 16:15 on PAL,
  so a full PAL or NTSC screen comes out 4:3. PAL/NTSC is taken from the
  monitor ID in CAMG, or else from the height (over 200 lines, 400
  interlaced, is PAL); the BMHD aspect fields are used without CAMG. GEM
  IMG files use the pixel size in their header. E.g. a PAL hires
  interlaced 640×512 picture is shown 4:3 (683×512), a PAL lores
  interlaced 352×556 overscan one 750×556 on a square-pixel screen. Stretching is limited to 2×; beyond that (ST medium's tall
  pixels) it also shrinks the other way. The info line says *aspect
  corrected*, and *Save IMG original* keeps the pixel shape in the header.
- **Colour**: pictures are quantised (median cut) and dithered
  (serpentine Floyd–Steinberg by default) to the display. On palette
  screens each window gets its own palette, set when it is topped; the
  system palette comes back when another program's window is on top.
  *Keep GEM colours* reserves white/black (≤16 colours) or the first 16
  pens (256 colours). True-colour screens (Falcon, graphics cards via
  EdDI/`vq_scrninfo`) get packed pixels directly.
- **Screen format check**: at start-up FView draws a few pens and colours
  on a one-pixel strip at the top of the screen (saved and put back
  straight away), copies them back and reads the bits. That gives the
  real pixel value of every pen, whether an 8-bit screen is chunky (one
  byte per pixel; FView then writes those bytes itself instead of using
  `vr_trnfm`), and where the red, green and blue bits sit in true colour,
  including byte-swapped (Intel order) 15/16-bit modes. What the driver
  reports is only used if this check can't run. The log build records both.
- **Picture menu** (all tools run as jobs with a progress panel and
  Cancel; the window stays movable and other windows usable):
  - *Duplicate* (^D) copies the picture in memory into a new window,
    titled "(copy N)", with its own dithering settings.
  - *Dithering...* (^T) opens a non-modal window for the top picture:
    dither method, serpentine, smooth shrink, its own or the system
    palette. *Apply* re-renders that window only, always from the
    original pixels kept in memory, so each window (and each duplicate)
    can try different settings. Windows you haven't changed follow
    Preferences.
  - *Reduce colours...* (^K) picks the picture's best 2–256 colours
    (median cut) and remaps it onto them with the window's dithering; the
    result becomes the window's new original (duplicate first to keep the
    old one).
  - *Resize...* (^R) to a width and height in pixels, optionally keeping
    the proportions; paletted pictures scale by nearest pixel, true colour
    ones are averaged when shrinking and blended when enlarging (*Smooth*).
    Big results ask first.
  - *Count colours* (^I): the different 24-bit colours the picture really
    uses (and how many palette entries, for paletted pictures), and the
    colours the eye sees on this screen with the current dithering (each
    2×2 block of the dithered output averaged). Also shown on the info
    line and in the Dithering window.
  - *Load palette...* (^L) reads JASC-PAL (`.PAL`), GIMP (`.GPL`), Adobe
    colour tables (`.ACT`, 768/772 bytes), raw RGB triples, Atari hardware
    palettes (16 words) and the palette of Degas (`.PI1-3`, `.PC1-3`) and
    NEOchrome files. For a paletted picture it asks *Replace* (use the new
    colours for the same pixel values) or *Map* (remap the pixels onto the
    new palette with dithering). *Save palette...* (Shift+^L) writes `.ACT`,
    `.GPL`, or JASC-PAL for any other extension.
  - *Share one palette* (^G, ticked when on) on palette screens builds one
    palette from all open pictures and shows them all with it, so they
    look right side by side and nothing flickers when windows are topped.
    It is rebuilt when pictures are opened, closed, reduced or resized.
- **Paletted pictures on 256-colour or high-colour screens** are shown
  without dithering by default, since their colours already fit (the
  palette maps straight through). Preferences › *Paletted pics: Dither
  them on 256+ colour screens* turns dithering back on; the Dithering
  window can change it per window.
- **Legible menus with any palette**: by default picture palettes never
  change pens 0 and 1 (white and black), nor pens 8 and 9 on 3D AES screens
  with 16 or more colours, so menus, window frames and dialogs stay
  readable whatever palette a picture or a palette file brings. Turn off
  Preferences › *Menu colours: Keep menu pens for the desktop* and pictures
  may use every pen; FView then rearranges the palette so pen 0 gets the
  picture's lightest colour, pen 1 its darkest and pens 8/9 the nearest
  greys. If a picture has too little contrast for that (a dark night shot,
  say), white and black are added to its colours, so the menus still read.
  The shared palette works the same way. *Keep GEM colours* on a
  256-colour screen still keeps the first 16 pens.
- **Long text**: laying out a large text file (over about 24 KB) after a
  window resize runs with a progress panel and can be cancelled, instead
  of freezing the desktop.
- **Saving**: *original* keeps the source depth (1/2/4/8-plane XIMG with
  palette, or 24-bit); *dithered* saves exactly what is on screen.
- **Printing**: needs a GDOS (GDOS, AMCGDOS, NVDI, SpeedoGDOS) with a
  printer driver on device 21 in `ASSIGN.SYS`. Pictures are dithered at
  printer resolution (fit to page or real size); text is laid out with the
  printer's system font; PDFs print the current page or all pages.
  Printing shows a progress panel with Cancel and the desktop stays usable;
  only the GDOS call that sends a finished page to the printer
  (`v_updwk`) can't be interrupted, and the panel says so while it runs.

- **Fonts**: with a GDOS (SpeedoGDOS, NVDI, FontGDOS...) fview loads its
  fonts at start. RTF documents are laid out in their own fonts and sizes:
  the RTF font table names are matched to your GDOS fonts (exact face,
  then the same face in the wanted weight, then the same family: serif,
  sans, mono), with right/centre/justified alignment, colours and the
  page's text width. PDF text uses a GDOS font of the right family.
  Without GDOS everything uses the system font. Plain text and Markdown
  always use the system font.
- **PDF rendering**: a page's images are scaled and dithered once for each
  page and size. When that takes a while (opening, resizing the window,
  zooming, changing page) a progress dialog with Cancel shows it; the
  window stays usable. Cancelling shows boxes where the images go until
  the next resize, zoom or page change.
- **GEM metafiles with pictures**: Easy-Draw and similar programs don't
  copy a placed picture into the .GEM file; they store the name of its
  GEM IMG file. FView looks for that file in the same folder as the
  metafile first (as named, then in upper or lower case), then at the
  original path saved in the file. Keep the .IMG next to the .GEM. A
  picture it can't find shows as a crossed box.
- **PDF images**: grey, colour, indexed and 1-bit images and image masks
  (Flate with PNG predictors, RunLength, JPEG, ASCII hex/85) are shown,
  scaled and dithered to the screen and cached, so scrolling stays quick.
  1-bit images (scanned pages, and PDFs that store each page as a picture)
  are anti-aliased with the system palette's greys when shrunk, which keeps
  small text readable; mono screens and printers get a clean threshold.
  Rotated images still show as boxes. Up to 3 MB of image data is kept
  per document; switch *Images* off in Preferences for boxes only.

## Preferences

Non-modal window (Options › Preferences, ^E); **Apply** takes effect at
once (re-dithers open pictures, re-lays out PDFs), **Save** writes
`FVIEW.INF` to `$HOME`, or next to the program. Options: start iconified,
MiNT workers, dither method and serpentine, opening zoom, smooth shrink,
per-picture/system palette, keep GEM colours, transparency background,
GIF transparency, PNG alpha, IFF mask and HAM/EHB, IMG system palette and
XIMG pen order, JPEG grey on mono, tab width, wrapping, 8-bit text charset,
Markdown markup, RTF pictures, PDF zoom/graphics/image boxes, dithering of paletted pictures on 256+ colour screens, keeping the menu pens, and print
size/dither/header. Format options apply to files opened afterwards.

## Step log

`make` produces two builds: `release/` without logging and `log/`, whose
`fview.prg` writes `FVIEW.LOG` next to itself (both programs append to it;
it is cleared at each start). Copy both programs of one build into the same
folder. `make release` or `make log` builds just one of them.

## Source

| File | |
|---|---|
| `main.c` | start-up, menus, event loop, drag & drop (`AP_DRAGDROP`), `VA_START`, keys, busy pointer |
| `win.c` | document windows, progress panel, scrolling, palettes, zoom, saving, picture tools, shared palette |
| `picdlg.c` | Dithering window, Reduce colours and Resize dialogs |
| `palette.c` | palette files, colour reduction, remapping, resizing, colour counts, shared palettes (no GEM code) |
| `render.c` | text layout and PDF drawing, shared by screen and printer |
| `job.c` | starting/polling `fvwork.ttp` workers (Pexec, pipes, `U:\SHM`) and cooperative TOS jobs |
| `worker.c`, `jobcore.c` | the worker program (`fvwork.ttp`, `fawork.ttp`), result memory and the step log |
| `jobexec.c` | what an FView / FConv job does (load, render, save, duplicate, reduce, resize, count, shared palette) |
| `fconv.c` | FConv |
| `pdf_save.c`, `deflate.c`, `arcio.c` | FConv's PDF writer and its deflate compressor (shared with FArchive) |
| `print.c`, `prefs.c`, `tree.c` | GDOS printing, preferences, the trees from the resource file |
| `wdlg.c` | the resource file (both programs), dialogs and alerts in windows |
| `rsc/mkrsc.py`, `rsc/lang/*.txt` | the resource files and their texts in six languages |
| `dec_*.c`, `dither.c`, `img_save.c` | decoders, quantiser/ditherer, IMG writer (no GEM code) |

## What has been tested, and what to check on the machine

No Atari toolchain or emulator was available where this was written, so:

- **Tested on a host** (`make hosttest`, `make paltest`, `make rendertest GEMINC=…`): every
  decoder against sample files of each format, dithering at 1, 2, 4, 8 and
  16-bit depths, lossless IMG round trips (original and dithered), and the
  text/PDF renderers through a stub VDI, including a 33-page LaTeX PDF and
  a PDF using compressed object streams. `paltest` checks colour counts,
  reduction, palette file round trips (JASC, ACT, GPL), shared palettes and
  the light/dark arrangement of the menu pens.
  Run under AddressSanitizer. `rsc/mkrsc.py` checks every language's
  resource files against the TOS limits, and `test/rscshow.py` loads them
  independently and checks that no dialog objects overlap.
- **Type-checked for the 68000** against the real mintlib and gemlib
  headers (clang M68k backend, `-Wall`, no warnings).
- **Not yet run on TOS/MiNT.** Worth watching on first runs:
  shared-memory blocks surviving the worker's exit (`U:\SHM`), the bit
  layout reported by `vq_scrninfo` on graphics cards, XIMG palette order
  with other programs' files (switchable in Preferences), and GDOS printer
  drivers' handling of `vrt_cpyfm`.

Known limits: PNG decoding reports progress while reading but not during
decompression; PDF text is drawn in a GDOS font of the right family (or the
system font) fitted to each run's width, not in the embedded fonts;
encrypted PDFs, rotated images and shadings aren't shown.

FArchive, the archiver that grew out of FConv, is its own project:
<https://github.com/FrankBRetro/farchive>.

## Licence

FView is released under the MIT License; see `LICENSE`.
Copyright (c) 2026 Francis C Bullen.

`src/stb_image.h` (PNG and JPEG decoding) is by Sean Barrett and
contributors and keeps its own licence (public domain or MIT, your
choice), stated at the end of that file.
