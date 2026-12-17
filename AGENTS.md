# AGENTS.md: working on acuens/press

acuens/press turns Markdown+ books into true vector PDF 1.7 (and pixels, and since 1.1 reflowable EPUB 3.3) in pure C99: a CLI
(`acuens-press`), a desktop studio (`acuens-press-studio`) and an embeddable library
(`libacuens_press.a`, header `include/acuens_press.h`). Writing a book with it, rather than
changing it? Read `skills/acuens-press/SKILL.md`.

## Hard rules

- **Pure C99, nothing added.** No third-party library, no libm (`apress_sqrtf` and its
  siblings in `apress_math.c`), no network, no external process, no `<math.h>`. New `#include`s
  must be on the allow-list in `test/audit.py` (`ALLOWED`). The studio's only dependency is
  acuens/ui, pinned file by file in `deps.lock` (`./build.sh update-deps TAG` moves the pin).
- **Size gates** (`build.sh` and `test/audit.py` agree; 1.1): `acuens-press` at most 415,000 B with
  GCC and 435,000 B with Clang, `acuens-press-studio` at most 535,000 B with GCC and 565,000 B
  with Clang, on Windows (MinGW), Linux and macOS. Every function `APRESS_COLD` (minimum size) but the few
  hot ones; the Windows link (LTO, no unwind tables, lld's merged sections) is in `link_flags`. The
  fields read most come first in the engine's large structures (`apress_doc`, `lctx`, `ep`, `apress_pdf`,
  `sctx`): within 128 bytes an access takes a one-byte offset (1.1.2: 3.4 KB less code). On Linux the
  linker aligns the code to 4 KB pages: a program grows or shrinks by whole pages.
- **Zero warnings**: `-std=c99 -O2 -Wall -Wextra -Wpedantic -Werror -ffp-contract=off`, GCC and
  Clang (the studio alone adds `-Wno-overlength-strings` for acuens/ui's 4.6 KB icon literal).
- **Deterministic**: `--deterministic` gives the same PDF bytes on every run; on one machine
  with the same fonts, GCC and Clang builds give the same bytes (no clock, no float contraction,
  no libm). Across machines the fonts must be the same files: `--font`, `--mono`, `--emoji-font`
  with `--no-system-fonts`. Never let a hash table's order or a pointer value reach the output.
- **Backward compatible**: a book that uses no new frontmatter key and no style sheet renders as
  before; a new look is a new key (`font_synthesis`, `density`, `toc_style: tag`...) or a CSS
  rule. If a change must move existing output, say so in `CHANGELOG.md` and in the test that
  pins it.
- **No class name means anything.** `src/apress_css.c` and `src/apress_flow.c` implement
  standard CSS on elements `(tag, id, classes, parent, place among siblings)`: never test a
  book's class name (`test_r5_css` greps both files; renaming every class of a book and its
  sheet must give the same PDF bytes, `pdf_audit.py --stylesheet` checks it end to end). The EPUB
  writer (`src/apress_epub.c`) copies a book's classes into its XHTML and never reads them
  (`epub_audit.py` renames them all: the same documents but for the names).
- **The PDF of 1.0.0, to the byte**: 1.1 changed no page. The PDF's `/Creator` is
  `APRESS_PDF_CREATOR` ("acuens-press 1.0.0", the layout's version), not `APRESS_VERSION`; a change
  that moves a sample's PDF bytes is a new layout version, said in `CHANGELOG.md`.
- **The PDF boundary**: `apress_pdf.c`, `apress_ttf_subset.c` and `apress_deflate.c` build and
  link alone (`test/pdf_seam_test.c`); they include `apress_pdf.h` / `apress_core.h` only and
  never name the engine.
- **No private data** in files, commits or remotes: `./build.sh audit privacy` scans every file
  and every git object for personal paths, tokens, keys and e-mail addresses. A sheet or font
  of your own machine is given to the tests through the environment, never by a path in a file.

## Commands

```sh
./build.sh build    # build/acuens-press, build/acuens-press-studio, build/libacuens_press.a
./build.sh test     # test_press (unit, fuzz, CSS, COLR and COLR v1 fuzz, scale, EPUB), seam, embed, selftests, pdf_audit.py and
                    # epub_audit.py e2e
./build.sh bench    # a hundred and one pages against the time (70 ms) and memory (16 MiB) gates, their EPUB (25 ms)
./build.sh audit    # binaries (size, imports, self-tests), source, workflows, privacy
./build.sh          # all of the above, in order
```

Environment: `CC` (default `cc`, `gcc` on Windows), `PYTHON` (a CPython 3.8+ with zlib),
`FUZZ` (mutations, default 6000: as many books, half as many style sheets, a tenth as many
colour fonts and as many COLR version 1 fonts, at least 500), `SANITIZE=0` (skip ASan + UBSan on Linux), `ACUENS_UI_DIR` (a local acuens/ui
tree), `APRESS_REF_CSS="a.css;b.css"` (style sheets `test_press` must read without one message
of their own: the two reference books' sheets). Windows: MSYS2 or Git Bash with MinGW-w64;
Clang with `CC=clang`. Runs under Bash 3.2 to 5.x.

Quick loops while editing the engine:

```sh
gcc -std=c99 -O2 -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -Iinclude -Isrc -Itest \
    -o build/test_press test/test_press.c src/apress_{pdf,ttf_subset,deflate,parse,math,chart,css,flow,render,epub,os}.c
./build/test_press --fuzz 300 --scale 200
python3 -I test/pdf_audit.py --pdf book.pdf          # any PDF the engine wrote, audited whole
python3 -I test/epub_audit.py --epub book.epub       # any EPUB the engine wrote: OCF, XML, package, links, ids, privacy
```

## Source map

| File | What it holds |
|---|---|
| `include/acuens_press.h` | the public API: open, stats, contents, fonts, PDF, pixels, sinks |
| `include/apress_pdf.h` | the PDF writer's API (pages, paths, text and colour glyphs, corners, axial and radial shadings, soft masks of alphas, clips of a path, box-shadows, images at an opacity, outlines, links) |
| `src/apress_parse.c` | arena, messages (said once), frontmatter keys (`FM_KEYS`), blocks, attributes (`{.a #id}`), inlines, code tokens |
| `src/apress_css.c` | the print CSS layer: sheets, selectors, the cascade, `var()` / `calc()`, colours (`hsl()`, slash syntax: `apress_color` in `apress_parse.c`), gradients (linear, radial), shadows, columns, backgrounds (`url()`), the twelve border longhands, `@font-face` (sources, weights, styles: `resolve_face` after the cascade), computed styles, `@page` (`:first` / `:left` / `:right` margins), SVG's classes |
| `src/apress_flow.c` | themes and design tokens, fonts (emoji first for emoji; R7: a style's faces as a role of its own, `apress_combo`), line breaking (CJK rules, text-indent, lines beside floats), blocks as boxes, CSS boxes (flex, grid, tables, floats, `position: absolute` with `z-index`, columns, opacity, shadows, mitered borders, `overflow: hidden` clips, background images), covers, banners, cards, contents, anchors and links, pagination, margin boxes, the API |
| `src/apress_render.c` | the page display tree to PDF, to pixels (own rasterizer: masks of round and path clips) and to any sink (radial gradients, gradients of alphas, shadows, COLR version 1 glyphs and faded images as pictures of its own; what a shaped clip holds drawn apart into one) |
| `src/apress_epub.c` | 1.1: the laid-out book as EPUB 3.3: the OCF ZIP (stored mimetype, Deflate of `apress_deflate.c`), the chapters (two passes: anchors to NCName ids per chapter, then every link to its place), XHTML of the CSS layer's tags and `ap-*` built-ins, charts and TeX as SVG from the display list, the book's `::: svg` made XML, `book.css` / `author.css` / `fonts.css`, subsets, `content.opf`, `nav.xhtml`, `toc.ncx`; `apress_epub_check` reads a container back (`--selftest`, tests) |
| `src/apress_math.c` | sqrt / sin / cos / log / exp without libm; TeX math boxes |
| `src/apress_chart.c` | `::: chart` and the SVG subset (groups, transforms, markers, linear and radial gradients, CSS; attribute names in any case) as vector items |
| `src/apress_pdf.c` | PDF 1.7 objects, xref, balanced page tree, `%%EOF`, axial and radial shadings, soft masks, COLR version 1 glyphs as forms, `/ActualText` spans |
| `src/apress_ttf_subset.c`, `src/apress_deflate.c` | TrueType subsets, COLR / CPAL (version 0 layers, version 1 paint graphs walked into fills), CBDT / CBLC, sbix; Deflate / zlib / PNG |
| `src/apress_os.c` | UTF-8 files, memory maps, clocks, the system's fonts (colour emoji too) |
| `src/apress_cli.c`, `src/apress_studio.c` | the CLI; the studio (acuens/ui) |
| `test/test_press.c`, `test/test_r5.h`, `test/test_r6.h`, `test/test_r7.h`, `test/test_epub.h` | unit tests, fuzzers, scale; R5's (boundaries, emoji, SVG, CSS); R6's (SVG names, pills, highlights, COLR version 1, the rest of print CSS, COLR v1 fuzz); R7's (`@font-face` faces, smooth shadows, mitered borders, `overflow: hidden` clips, the page's header, cards in columns, anchors and links); 1.1's EPUB (the container read back by a ZIP walker of its own, chapters, links, ids, notes, SVG, covers, subsets, privacy) |
| `test/epub_audit.py` | the independent EPUB 3.3 checker (standard library only): OCF, every XML parsed, the manifest whole, links and fragments, ids, privacy, determinism, renamed classes |
| `docs/ARCHITECTURE.md` | how all of it works, in prose |

## CLI

```text
acuens-press build <in.md> -o <out.pdf> [--theme paper|print|dark] [--page A4|A5|Letter|16:9]
             [--font FILE] [--mono FILE] [--emoji-font FILE] [--style FILE.css]... [--no-system-fonts]
             [--deterministic] [--json]
acuens-press build <in.md> -o <out.epub> [--format pdf|epub] [--embed-fonts] [--no-cover] [--identifier S]
             [--publisher S] (and the options above)            # 1.1: EPUB 3.3
acuens-press render <in.md> -o <dir> [--dpi 150] [--pages 1-5]     # PNG pages (the same font and style options)
acuens-press inspect <in.md> [--json]                               # pages, contents, fonts, messages
acuens-press --selftest | --bench [--pages N] [--json] [--gate-epub-ms N] | --version | --help
```

Exit codes: 0 done, 1 input / output / font failure (a book over 256 MB, a missing file),
2 a bad command line (an EPUB option for a PDF too). `--json` prints the schema `acuens-press/1` (pages, bytes,
fonts, toc, warnings, build_ms; an EPUB's `"format": "epub"`, chapters, images, svgs, its embedded subsets as fonts,
epub_ms).

## Library

`apress_open_file` / `apress_open_memory` (with `apress_options`: theme, page, fonts by path or
in memory, `emoji_path`, `style_paths` / `nstyles`, `no_system_fonts`, `deterministic`) ->
`apress_build_pdf` / `apress_write_pdf`, `apress_build_epub` / `apress_write_epub` (1.1, with
`apress_epub_opts`: embed_fonts, no_cover, identifier, publisher, rights), `apress_render_png` / `apress_render_rgba` /
`apress_render_sink`; `apress_toc_*`, `apress_warning_*`, `apress_font_*`, `apress_get_stats`;
`apress_close`. Every message a book causes is a warning, never a crash; check
`apress_warning_count` after opening.

## Adding or changing a feature

1. Frontmatter key: add it to `FM_KEYS` / `FM_OFF` (`apress_parse.c`) and `apress_meta`
   (`apress_internal.h`); read it in `design_tokens` or `page_setup` (`apress_flow.c`), or in
   `apress_epub.c` for the EPUB's metadata; an unknown value gives a warning and the default.
2. CSS property: its name in `PROPS` and its way of being read in `PR[]` (`apress_css.c`: a
   keyword list, a length, four lengths, a number, or by hand in `apply`), its field in
   `css_style` (inherited ones first); the layout reads the computed style, never a class name.
   A property the engine does not draw but a sheet may hold goes after `P_ACCEPTED` (read, kept
   for SVG's classes, no message).
3. Spacing of the dense scale: `CP(normal, compact)` in `apress_flow.c`; the normal value stays
   bit for bit what it was.
4. A test in `test/test_press.c` / `test/test_r6.h` (the in-memory test font; checks on boxes,
   items, PDF bytes) and, for whole-PDF properties, in `test/pdf_audit.py`; what the EPUB shows of
   it in `test/test_epub.h` and `test/epub_audit.py`; an example in `examples/`.
5. Document it: `README.md`, `README_CN.md`, `docs/ARCHITECTURE.md`, `CHANGELOG.md`, and the
   skill when authors meet it.
6. `./build.sh` with GCC and with Clang: build, test, bench and audit all pass, sizes under the
   gates, 0 warnings.
