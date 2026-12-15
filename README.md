# Acuens / press

[中文](README_CN.md)

Books written in plain text, published as true vector PDF 1.7 and (1.1) reflowable EPUB 3.3 in
pure C99, from scratch: no browser, no TeX, no FreeType, no HarfBuzz, no zlib, no libpng, no PDF
or ZIP or XML library, no C++, not even libm. A Markdown+ manuscript a person or an agent can write becomes a book with a cover, a
table of contents, numbered headings, cards and callouts, columns, long tables that repeat
their header on every page, code, TeX formulas, charts and vector diagrams, in milliseconds.
A book can also bring a standard print style sheet: the pages come out as a browser prints
them, with no class name meaning anything to the engine.

Three things share one engine:

- **`acuens-press`**, a headless publishing command (at most 415 KB; 435 KB with Clang): `build` a PDF or an
  EPUB, `render` pages as PNG, `inspect` a book, all with JSON reports for tools and agents.
- **`acuens-press-studio`**, a native 60 fps desk (at most 535 KB; 565 KB with Clang) drawn by
  [Acuens UI 1.0.0](https://github.com/acuens/ui), pinned in `deps.lock`: the contents on the
  left, the pages in the middle, laid out again the moment the manuscript is saved.
- **`libacuens_press.a`**, the engine as a static library (`include/acuens_press.h`), and its
  PDF writer on its own (`include/apress_pdf.h`), which needs nothing else at all.

## What the pages are made of

- **Text stays text.** Every glyph comes from the font itself: TrueType and TrueType
  collections are parsed here, subset to the glyphs a book uses (composite glyphs and their
  components included, table checksums recomputed) and embedded as CIDFontType2 with
  Identity-H and a ToUnicode map, so every character can be selected, searched and copied
  back, Chinese and Latin alike. A 26 MB CJK font becomes about 130 KB inside the showcase.
- **Everything else is paths.** Fraction rules, radicals, stretched delimiters, big
  operators, chart lines, bars, dots, grids and the SVG subset are vector paths in the PDF:
  they stay sharp at any zoom. Images are Flate-compressed XObjects (PNG decoded here, JPEG
  passed through).
- **Colour emoji, still text.** 🧭 💡 📊 ⚠️ come from the system's colour emoji font (Segoe UI
  Emoji, Apple Color Emoji, Noto Color Emoji) ahead of every other font: COLR version 1 paints
  (Windows 11's glossy Fluent emoji: layers of glyphs round radial and linear gradients,
  transforms, composites) as one form XObject a glyph of native radial and axial shadings with
  soft masks for their alphas, COLR version 0 layers as vector glyphs in their palette's colours,
  CBDT and sbix pictures as images, each in a `/ActualText` span, so copying gives back the very
  characters (U+FE0F included; U+FE0E asks for the text presentation).
- **Chinese typesetting by default.** Closing punctuation never starts a line, opening
  punctuation never ends one, a quarter em separates ideographs from Latin letters and digits,
  and justified lines share their slack between spaces and the gaps around CJK characters.
- **Pages the way a publisher wants them.** A heading never ends a page alone, a paragraph
  keeps two lines together at both ends, cards and formulas stay whole when they fit, tables
  repeat their header row on a new page, long code continues on the next, footnotes go to the
  bottom of the page that cites them. The contents are laid out before pagination with room
  for their page numbers, which are filled in afterwards and link to their pages; the PDF
  carries the same tree as bookmarks.
- **The same bytes every time.** `--deterministic` (or `SOURCE_DATE_EPOCH`) gives the same PDF
  byte for byte: no clock, a document ID made from the content, mathematics without libm in a
  fixed order of operations (`-ffp-contract=off`). On one machine with the same fonts, GCC and
  Clang builds write the same bytes; across machines, name the fonts (`--font`, `--mono`,
  `--emoji-font`) and add `--no-system-fonts` as well as `--deterministic`.
- **Fast and small.** A hundred-page book with CJK and Latin text, tables, formulas, charts,
  code and footnotes (101 pages) is parsed, laid out and written in about 45 ms with a 12 MiB
  peak on a desktop machine; the gates are 70 ms and 16 MiB. A book may be 256 MB.

## Build

Linux, macOS (12+), Windows (MinGW-w64 gcc or clang in MSYS2 or Git Bash). Bash 3.2 to 5.

```sh
./build.sh build      # build/acuens-press, build/acuens-press-studio, build/libacuens_press.a
./build.sh test       # unit tests and fuzzing, the PDF boundary alone, the library embedded,
                      # the showcase checked by an independent PDF auditor, the studio
./build.sh bench      # a hundred pages: time and peak memory against the gates
./build.sh audit      # sizes, libraries, hardening, symbols, sources, workflows, privacy
```

Only the studio has a dependency, [Acuens UI](https://github.com/acuens/ui) 1.0.0, pinned in
`deps.lock` to an immutable commit, its archive and every file used, by SHA-256. The first
build downloads it into `build/_deps/acuens-ui-1.0.0` and checks it before anything is kept;
later builds check the cached files and download nothing. Offline, or with a checkout of your
own: `ACUENS_UI_DIR=/path/to/ui ./build.sh build` (the audit still requires it to match
`deps.lock`). Nothing follows a branch: only `./build.sh update-deps v1.2.3` moves the pin.

The CLI links only the C library: KERNEL32 and the UCRT on Windows, `libc.so.6` (glibc 2.34 or
newer) on Linux, libSystem on macOS. The studio adds the system's window libraries; on Linux it
still links only `libc.so.6` and speaks X11 over its socket.

## Use

```sh
acuens-press build book.md -o book.pdf                    # --theme paper|print|dark, --page A4|A5|Letter|16:9
acuens-press build book.md -o book.pdf --deterministic --json
acuens-press build book.md -o book.pdf --style print.css      # a print style sheet (also style: in the frontmatter)
acuens-press build book.md -o book.pdf --font body.ttf --mono mono.ttf --emoji-font emoji.ttf --no-system-fonts
acuens-press build book.md -o book.epub                   # EPUB 3.3 (or --format epub); --embed-fonts, --no-cover
acuens-press build book.md -o book.epub --identifier urn:isbn:9780000000002 --publisher "Acuens" --json
acuens-press render book.md -o pages/ --dpi 150 --pages 1-3
acuens-press inspect book.md --json                       # pages, fonts, contents, warnings
acuens-press --selftest
acuens-press --bench
acuens-press-studio book.md                               # PgUp/PgDn, Ctrl+E export, Ctrl+0 fit, T theme, D two pages
acuens-press-studio --snapshot shots/ book.md             # studio-light.png and studio-dark.png, no window
```

Exit codes: 0 success, 1 an input, output, font or layout failure, 2 a bad command line (every
command refuses options it does not know). Fonts: LXGW WenKai GB Screen and its monospace
sibling first, then the system's CJK and Latin fonts, the colour emoji font ahead of them for
emoji; `--font`, `--mono` and `--emoji-font`, or `font:`, `mono:` and `emoji_font:` in the
frontmatter, choose others, and `--no-system-fonts` uses those alone. Malformed input never stops a book: an unclosed
fence, container or formula becomes text and a warning with its line number.

## A manuscript

````markdown
---
title: 期权定价入门
author: Acuens
toc: true
number_headings: true
---

::: cover
badge: 讲义 · Lecture notes
从无套利出发，推导 Black-Scholes 公式。
:::

# 看涨期权 Call options

到期盈亏是 $\max(S_T - K, 0) - c$，价格满足

$$
C = S_0 N(d_1) - K e^{-rT} N(d_2) \tag{1}
$$

::: chart
type: line
title: Payoff at expiry
x: 80, 90, 100, 110, 120
series "Long Call" #A84C12: -8, -8, -8, 2, 12
:::

::: tip 提示
表格跨页时会在每一页重复表头。
:::
````

The full syntax, the formula and chart reference and the layout rules are in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md); [examples/showcase.md](examples/showcase.md) is
a nine-page book that uses all of it.

## A design system in the frontmatter

A book's look is declared, not hard-coded. Design tokens in the frontmatter (`primary`,
`accent`, `page_bg`, `card_bg`, `ink`, `ink2`, `line`, `code_theme: dark`, `heading_style: bar`,
`table_style: solid`, `figure_frame: true`, `toc_depth`, `toc_style: pill`, `strong_mark: true`)
restyle the theme; none set, a book looks exactly as before. Two-colour linear gradients
(`#0D1B2A,#102A3A`) are native PDF axial shadings (`/ShadingType 2`), drawn the same in pixels.
`::: cover` with `bg:` makes a full-bleed cover (top bar, badge, kicker, title, subtitle with
inline Markdown, pills, a `::: svg` in a glass box, a footer); `::: svg fullbleed` a full page.
`::: banner` opens a chapter in a dark gradient box (its `#` title still an H1 of the contents,
the bookmarks and the header) with a `::: goal`; `::: card head=… badge=… bar=… top=… bg=…
dark=true align=center` styles a card, columns included; `::: toc` puts the contents where it
stands; `==@teal:Call==` is a coloured capsule. [examples/design.md](examples/design.md) shows
all of it.

Editorial precision on top of it, each a key of its own: `font_synthesis: none` (no stroked
synthetic bold anywhere, for single-weight CJK fonts; bold becomes a deeper ink),
`font_size: 10pt`, `line_height: 1.72`, `margin: 19mm 17mm 18.5mm 17mm` (one, two, three or four
lengths, exact), `density: compact` (the publishing scale for every component), `toc_style: tag`
with a subtitle and `{.notoc}` headings, `strong_mark: "#0F766E"`, `::: banner header="…"`,
`::: note icon=none`, `[text]{pill}` capsules that never break, figures that keep their own
number (`::: figure 图 1-1 …`), a dark card whose code sits on the card itself, and cover footers
that wrap instead of colliding. [examples/editorial.md](examples/editorial.md) uses all of it;
[skills/acuens-press/SKILL.md](skills/acuens-press/SKILL.md) is the authors' (and agents')
handbook, [AGENTS.md](AGENTS.md) the contributors'.

## Print CSS

`style: print.css` in the frontmatter (several, comma-separated), `--style FILE.css` (repeatable)
or a `::: style` block bring a standard W3C print style sheet. Every block is an element with
its HTML tag (`h2`, `p`, `ul`/`li`, `table`/`thead`/`th`/`td`, `pre`, `blockquote`, `figure`,
`svg`, `strong`, `em`, `code`, `a`, `span`), classes and ids come from `::: div .a .b`,
`::: section #x`, `::: .a`, any container's `::: card .a`, a `{.a #x widths=...}` line before a
table, list, quote, paragraph or code (or `::: table .a` round a table), heading attributes `{#id .a .notoc}` and inline spans
`[text]{.a .b}` (`[text]{#B91C1C}` is a colour alone). Every block's `#id` (any letter first:
`#ch1`, `#front`) is an anchor; `::: a .row href=#ch1` makes a whole block a link and
`[text](#ch1){.a}` gives a link classes. The sheet is read whole: comments,
`@media print` / `all` (`screen` skipped), `@font-face` (a `src` list of `url()`s beside the sheet or
`file:///`, `font-weight` and its ranges, `font-style`: a family's bold and italic files used as they
are, never stroked or slanted again, and a second family for another script), `@page` with `:first`, `:left`,
`:right`, named pages (`page: chap`) and the six margin boxes with `counter(page)` and
`counter(pages)`; selectors with the four combinators, `:root`, `:first-child`,
`:last-child`, `:only-child`, `:nth-child()`, `:nth-last-child()`, `:not()`, `::marker`,
`::before`, `::after`; the cascade with `!important`, inheritance with `inherit`, `initial`,
`unset`; `var()` with fallbacks, `calc()`, colours as `#hex`, names, `rgb()` / `rgba()`, `hsl()` /
`hsla()` and CSS Color 4's `rgb(15 118 110 / 20%)`, multi-stop `linear-gradient()` at any angle
and `radial-gradient()` (circle or ellipse, the four sizes, `at` a position) as native PDF
shadings, `background-image: url(...)` with `background-size` (`cover`, `contain`, lengths),
`background-position` and `background-repeat`, `box-shadow` (outer and inset, blurred smoothly as
native shadings under a soft mask), `opacity` on an element and all it holds, `text-indent` (2em, or a
hanging -1.5em), corners of their own (`50%` a circle) and borders of their own (the twelve
`border-top-width` ... `border-left-color`; sides of other colours mitered round the corners),
negative margins, `display: flex` and `grid` (equal-height
rows), `position: relative` and `absolute` with `z-index` (under the flow below 0, over it in
order from 0), `float` and `clear` (lines wrap round a float), columns (`column-count`,
`column-width`, `column-gap`, `column-rule`, `column-span: all`, balanced, a page of columns at
a time), `overflow: hidden` clipping all it holds to its round corners (on every page), tables, lists
and paged-media breaks; an `@page` rule leaves the page to the sheet (the built-in header and footer
only when the frontmatter asks). No class name means
anything to the engine: rename every class in a book and its sheet and the PDF is the same to
the byte. `::: svg` drawings take the sheet's `var(--x)`, their element's `color` as
`currentColor` and its `.class` rules (`fill`, `stroke`, `font-size` ...), and
`<radialGradient>` as well as `<linearGradient>`; their attribute names are read in any case
(`viewbox`, `refx`, `markerwidth` from an HTML serializer work as `viewBox`, `refX`, `markerWidth`).
A trade paperback for Amazon KDP is a sheet away: `@page { size: 6in 9in }` with a mirrored
gutter in `@page :left` / `@page :right` (the text as wide as the narrower of the two).
[examples/print-css.md](examples/print-css.md) with
[examples/print-css.css](examples/print-css.css) shows it; a book without a style sheet is laid
out exactly as before.

## EPUB 3.3

The same book, laid out once, also comes out as a reflowable EPUB 3.3 for Kindle (KDP), Apple
Books, Kobo, Google Play Books, WeChat Read and Calibre: `-o book.epub` (or `--format epub`).
The OCF container, its ZIP and its Deflate are the engine's own (`src/apress_epub.c` with
`src/apress_deflate.c`): the `mimetype` first and stored, `content.opf` (identifier, title, BCP 47
language, creator, publisher, rights, description, date, `dcterms:modified`, the cover both ways,
`properties="svg"` exactly where a chapter draws), `nav.xhtml` and `toc.ncx`, one XHTML5 document
per chapter (a new one at each `#` heading, `::: section`, `::: banner` and page break). Every
`#id` link goes to its chapter and anchor, ids are valid NCNames (no CJK or fullwidth punctuation)
and never twice in a document,
footnotes are EPUB 3 pop-up notes, code keeps its colours, and charts and TeX are inline SVG drawn
from the PDF's own display list (formulas in ems of the text, in its colour); a book's `::: svg`
becomes well-formed XML (SVG's own spelling of names, no script). A book's print style sheet comes
along as `author.css` without `@page`, `@font-face` or a host path, its pictures bundled, its
`@media (prefers-color-scheme: dark)` and other feature queries kept, so the EPUB looks as the PDF
does; a light book's sheets without a night of their own get one (the page inverted with its hues
kept, pictures as they are); `book.css` carries the theme. The cover is `cover_image:` in the
frontmatter, or a `::: cover` (or a sheet's full-bleed first page) drawn at 144 dpi.
`--embed-fonts` embeds subsets of the book's fonts; by default readers use their own.
`identifier:`, `publisher:`, `rights:` and `description:` fill the metadata. `--deterministic`
gives the same bytes every time, with GCC and with Clang, and the PDF of 1.1 is 1.0's to the byte.
`test/epub_audit.py` checks every EPUB of the samples with the standard library alone.

## Embedding

```c
#include "acuens_press.h"

char err[256];
apress_options o = {0};
o.deterministic = 1;
apress_doc *d = apress_open_file("book.md", &o, err, sizeof err);
if (!d) { fprintf(stderr, "%s\n", err); return 1; }
printf("%d pages\n", apress_page_count(d));
apress_write_pdf(d, "book.pdf");               /* or apress_build_pdf: the bytes in memory */
apress_write_epub(d, NULL, "book.epub");       /* 1.1: or apress_build_epub; apress_epub_opts for fonts, cover, metadata */
uint8_t *png; size_t n;
apress_render_png(d, 0, 144, &png, &n);         /* or apress_render_rgba, or apress_render_sink */
apress_free(png);
apress_close(d);
```

Link `build/libacuens_press.a`: every global symbol starts with `apress_`, and there is no
`main`. `apress_render_sink` streams a page as fills, strokes, rectangles, images and clips to
callbacks of your own: that is how the studio draws its pages through Acuens UI.

The PDF writer works alone, without the Markdown parser, the layout or any UI:
`src/apress_pdf.c`, `src/apress_ttf_subset.c` and `src/apress_deflate.c` with
`include/apress_pdf.h` (fonts, subsetting, text, paths, images, bookmarks, links).

## License

MIT. The default fonts, LXGW WenKai GB Screen and LXGW WenKai Mono GB Screen, are not part of
this repository; they are free fonts under the SIL Open Font License, found on the system.
