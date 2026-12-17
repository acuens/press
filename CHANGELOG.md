# Changelog

All notable user-facing changes to this project are documented here.

## v1.1.2

- **Size**: about 5 KB less code with no output changed (the fields read most first in the engine's large structures, the
  EPUB writer's copies of the layout's helpers and of the PDF's date shared, its ZIP headers and checks written once): more
  than the 4 KB page by which the Linux linker grows or shrinks a program (Ubuntu's Clang build of `acuens-press` was one
  page over the 435,000 B gate). PDFs are 1.0.0's to the byte; an EPUB differs from 1.1.1's in its generator alone.

## v1.1.1

- **EPUB**: the package's manifest no longer adds one to a null pointer for the `mimetype` entry, the one name without a
  `/` (undefined behaviour in C99, reported by Clang's UBSan on every EPUB). No output changed but the version: PDFs are
  1.0.0's to the byte, and an EPUB differs from 1.1.0's only in its generator, `acuens-press 1.1.1`.

## v1.1.0

- **EPUB 3.3 from the same book** (`src/apress_epub.c`, pure C99, no ZIP or XML library): `acuens-press build book.md -o
  book.epub` (an output named `.epub` in any case, or `--format epub`) writes the laid-out book as a reflowable EPUB 3.3
  for Kindle (KDP), Apple Books, Kobo, Google Play Books, WeChat Read and Calibre. The OCF container is written by the
  engine: the `mimetype` first, stored, its text at offset 38; every other entry deflated by `apress_deflate.c` (raw RFC
  1951) or stored when that is not smaller; CRC-32, UTF-8 names, and with `--deterministic` the same bytes every time
  (2026-01-01T00:00:00Z, or `SOURCE_DATE_EPOCH`), with GCC and with Clang.
- **The package**: `content.opf` (`dc:identifier` from `--identifier`, `identifier:` or `urn:acuens:press:` and sixteen hex
  digits of the title and the manuscript; `dc:title`, a BCP 47 `dc:language`, creator, publisher, rights, description,
  date, `dcterms:modified`; the cover as `properties="cover-image"` and EPUB 2's `<meta name="cover">`;
  `properties="svg"` exactly on the chapters that hold an `svg` element; `<spine toc="ncx">`), `nav.xhtml` (the contents as
  nested lists, a level deeper at most, never an empty list; hidden landmarks) and `toc.ncx` for EPUB 2 readers.
  `toc: true` puts the contents in the spine after the cover.
- **Chapters and links**: a new XHTML document at each top-level `#` heading, `::: section`, `::: banner` and page
  break (never an empty one). The book is written twice: every anchor first gets its chapter and an XML id (an NCName:
  `id-` before an id that does not start with a Latin letter or `_`, `-2` after one used already in its document; CJK and
  fullwidth punctuation, U+3001 - U+303F and U+FF00 - U+FFEF, never in it, nor two `-` together or one at its end:
  `# 为什么？` is `id-为什么`), then
  every `#id` link is written to its place (`#x` or `chNNN.xhtml#x`); a link to nothing becomes a `span`. `::: a href=`
  is itself the link and nothing in it another (EPUB forbids `a` in `a`); any other container's `href=` puts its content
  in one link. Footnotes are EPUB 3 notes (`epub:type="noteref"`, `footnote`) at the end of the chapter that first
  refers to them, with a link back.
- **The book's elements as its style sheets see them**: the tags of the print CSS layer (`section`, `aside`, `header`,
  `figure`, `nav`, `table` with `thead` and `tbody` ...) with the book's classes and ids copied as they are, so a book's
  sheets style its EPUB as they style its PDF; built-in containers carry `ap-*` classes styled by `book.css` from the
  theme and the design tokens (grounds translucent or with their own ink: readers' night modes stay readable); code
  tokens as `span.kw .str .cm .num .fn .punct`; tables with their alignments and `widths=`; task boxes; pictures as
  `images/img001.png` (re-encoded from their pixels: no chunk of the file's own) or `.jpg` as they are.
- **Drawings as SVG**: charts and TeX (inline `$...$` in ems of the text, in its colour; display `$$...$$` with its number)
  as inline SVG from the same display list as the PDF, each run of text as wide as in the PDF whatever the reader's font;
  a book's `::: svg` cleaned into well-formed XML: its own root and view box, SVG's names (`viewBox`, `refX`,
  `markerWidth`, `linearGradient`, `clipPath` ...) restored, every element closed, a name given twice once, ids renamed
  apart from the chapter's, no `script`, event attribute, foreign object or reference outside the drawing, theme colours
  (`accent`, `ink` ...) as the book's own, a colour of `var()` moved into `style` where CSS reads it.
- **Style sheets**: `author.css` is the book's sheets as a reader takes them: `@media print` and `all` unwrapped (what the
  PDF reads), `@media` of a feature query (`(prefers-color-scheme: dark)`, `screen and (max-width: ...)`) kept with its
  rules for the reader (but for print alone), screen-only rules, `@page`, `@font-face` and `@import` left out, each `url()`
  picture bundled (or `none`); no host path, `file:///` or user name anywhere in the EPUB. A light book's sheets without a
  night of their own end with one: `@media (prefers-color-scheme: dark)` inverts the page with its hues kept and the
  pictures back, so dark headings, light cards and light drawings stay readable; the cover's document links `book.css`
  alone (its picture as drawn, in any mode).
- **Covers**: `cover_image:` (a PNG or JPEG), else a `::: cover` first page (or, with style sheets, a container alone on a
  full-bleed first page of a page name of its own) drawn at 144 dpi as `cover.png`; `--no-cover` leaves it out; a book
  without a cover gets none.
- **`--embed-fonts`**: TrueType subsets (`apress_ttf_subset.c`) of the code points the book and its sheets (`content:
  "..."`) write, the monospace font of its code (of all of them when an `@font-face` of the sheets names its file too: one
  subset, no character of a label or a drawing's text missing), the sheets' `@font-face` faces under their own family
  names, in `OEBPS/fonts/` with `fonts.css`; a font whose
  licence forbids embedding (fsType 2) is left out with a message. Without it the EPUB uses the reader's fonts.
- **Frontmatter**: `identifier:`, `publisher:`, `rights:`, `description:` and `cover_image:` (optional, without a message;
  the PDF reads none of them).
- **CLI**: `--format pdf|epub`, `--embed-fonts`, `--no-cover`, `--identifier`, `--publisher` (the EPUB's options refused
  for a PDF, exit 2); `--json` of an EPUB (`"format": "epub"`, chapters, images, svgs, the subsets as fonts, `epub_ms`);
  `--bench` times the EPUB of the same hundred pages too (gate 25 ms); `--selftest` builds an EPUB, inflates every entry,
  checks its CRC-32 and reads its XML back.
- **API**: `apress_epub_opts`, `apress_build_epub`, `apress_write_epub`; `APRESS_VERSION` 1.1.0 (`APRESS_SCHEMA` and
  `APRESS_PDF_VERSION` as they were).
- **Pixels**: a page drawn as pixels (`render`, `apress_render_rgba` / `apress_render_png`, the EPUB's cover, the studio)
  is the page's size times the scale rounded down, every pixel inside the page, so a full-bleed ground reaches the last
  column and row; 1.0.0 rounded to the nearest, and a last column or row partly outside the page kept a pale fringe of the
  white canvas. Such a page is one pixel narrower or shorter than in 1.0.0 (A4 at 144 dpi: 1190 x 1683, was 1191 x 1684).
- **PDF unchanged**: every PDF is 1.0.0's to the byte. Its `/Creator` names the version of the page layout
  (`acuens-press 1.0.0`, `APRESS_PDF_CREATOR`), which 1.1 did not change.
- **Tests**: `test/test_epub.h` (the container read back by a ZIP walker of its own, chapters, links, ids, notes, code,
  tables, SVG, covers, subsets, privacy, determinism); the fuzzers write an EPUB of every mutated book and sheet and check
  its container and XML; the scale test writes a thousand sections as EPUB within 300 ms, linearly; `test/epub_audit.py`
  (standard library only) checks the samples, an `--embed-fonts` book and `print-css` with every class renamed.
- **Gates**: `acuens-press` at most 415,000 B (GCC) and 435,000 B (Clang), the studio 535,000 B and 565,000 B.
- **Known limits**: the studio previews and exports PDF only (it links the EPUB writer, unused); a subset's cmap maps
  the first code point of each glyph (another drawn by the same glyph takes the reader's font); positioned and floating
  elements, columns and page rules of a book's sheets are the reader's to honour.

## v1.0.0

- **Initial release**: Markdown+ books to true vector PDF 1.7 in pure C99, with no third-party library at all: its own
  Deflate, PNG reader and writer, TrueType and TTC parser, glyph subsetting with a ToUnicode map, TeX math layout,
  charts, SVG subset and rasterizer, and mathematics without libm. Chinese and English text can be selected, searched
  and copied back from every page; `--deterministic` gives the same bytes every time.
- **`acuens-press`**, the headless publishing command: `build` a PDF (themes paper, print and dark; A4, A5, Letter, 16:9
  or any size), `render` pages as PNG, `inspect` a book, `--json` reports, `--selftest` and `--bench` (a hundred and one pages
  in about 45 ms; gates 70 ms and 16 MiB). Chinese file names work on Windows.
- **Publishing layout**: cover, table of contents with filled-in page numbers and links, numbered headings, PDF
  bookmarks, CJK line breaking and spacing, justified text, keep rules against orphans and widows, cards, callouts,
  columns, figures, footnotes on their page, and tables that repeat their header on every page.
- **A design system in the frontmatter**: tokens for the brand and accent colours, page, cards, ink and rules, dark
  code on light pages, barred H2s, solid tables, framed figures, the contents' depth and capsule style, marked bold;
  native PDF linear gradients (axial shadings) drawn the same in pixels; full-bleed covers with a picture in a glass
  box, `::: svg fullbleed` pages, chapter `::: banner`s, styled `::: card`s, `::: toc` where it stands and inline
  `==@teal:capsules==`. A book without tokens looks exactly as before.
- **SVG as books draw it**: `<defs>` markers and arrows, `rgb()` / `rgba()` / `#rrggbbaa`, `stroke-dasharray`, XML
  entities, turned and monospaced text; `\mathcal` capitals, wide `\widehat`, `\text{P\&L}`; wrapped captions, cover
  subtitles and legends; footnotes inside columns and figures; no rivers in narrow columns.
- **Linear at any length**: parsing (slugs, footnotes), pagination, decoration, anchors and the PDF's outline and links
  scale linearly (forty thousand pages laid out in under half a second); the cross-reference table takes 64-bit offsets.
- **Editorial precision**: `font_synthesis: none` (no `2 Tr` stroke in the PDF and no stroked outline in pixels; bold
  set apart by a deeper ink, white on dark grounds), `font_size`, `line_height`, margins of one to four lengths applied
  exactly, `density: compact` (the publishing scale for paragraphs, lists, headings, banners, callouts, cards, tables,
  code, figures, columns and contents), `toc_style: tag` with a rule and a subtitle (`::: toc …`, `toc_subtitle:`),
  `{.notoc}` headings out of the contents and the bookmarks, the contents' pages headed "目录" / "Contents", a running
  header that gives the chapter the room the title leaves, `::: banner header="…"`, `::: note icon=none`,
  `strong_mark: "#rrggbb"` also in list items, `[text]{pill}` and `{badge}` capsules that never break (and widen their
  table column), figures that keep their own number (`::: figure 图 1-1 …`), the code of a dark card on the card itself,
  cover labels with `pill_radius:` and a spaced `kicker_spacing:`, cover footers that wrap instead of colliding, and a
  0.45 pt border round inline code. `examples/editorial.md` uses all of it.
- **ISO 32000-1 to the letter**: every PDF ends with `%%EOF` (R1 to R3 wrote `%EOF`); more than 64 pages make a balanced
  page tree of nodes of at most 64 kids; a book may be 256 MB, and one too large is told apart from one missing.
- **Print CSS** (`src/apress_css.c`): `style:` in the frontmatter, `--style FILE.css` (repeatable,
  `apress_options.style_paths`) and `::: style` blocks bring standard W3C print style sheets, read whole: `@media
  print`, `@font-face`, `@page` with `:first` / `:left` / `:right`, named pages and the six margin boxes
  (`counter(page)`, `counter(pages)`); the four combinators, structural pseudo-classes, `:not()`, `::marker`,
  `::before`, `::after`; the cascade with `!important`, `inherit` / `initial` / `unset`, `var()` with fallbacks and
  `calc()`; boxes with margins, borders and corners of their own, multi-stop `linear-gradient()` at any angle,
  `overflow: hidden` clipping to the corners, `position: relative`, `display: flex` and `grid`, CSS tables, lists and
  paged-media breaks. Blocks are elements of their HTML tag with classes and ids from `::: div .a #b`, `::: section`,
  `::: .a`, `::: card .a`, `::: table .a`, `{.a widths=…}` before a table, list, quote, paragraph or code, `## Title {.a}` and inline
  `[text]{.a}`. No class name means anything to the engine: renaming every class of a book and its sheet gives the
  same PDF bytes (checked by `test_press` and by `pdf_audit.py --stylesheet`). `::: svg` drawings take the sheet's
  `var(--x)`, their element's `color` as `currentColor` and its `.class` rules. `examples/print-css.md`.
- **Colour emoji**: the system's colour emoji font (Segoe UI Emoji, Apple Color Emoji, Noto Color Emoji; or
  `emoji_font:` / `--emoji-font`) goes first for emoji: COLR / CPAL layers as vector glyphs in their palette's colours,
  CBDT / CBLC and sbix pictures as images, each in a `/ActualText` span so copying gives back the very characters;
  U+FE0F / U+FE0E choose the presentation.
- **SVG completed**: `<g>` / `<a>` with inherited paint, font and `transform` (translate, scale, rotate, matrix,
  chained), markers drawn from their own shapes at `marker-start` and `marker-end` (`orient`, `refX` / `refY`,
  `markerUnits`), the view box clipping the drawing, `<text>` white space collapsed as SVG does, and
  `<linearGradient>` fills as native shadings; at most 4,000 elements, said when cut.
- **PDF writer**: corners of their own (`apress_pdf_rect_r4`, `apress_pdf_clip_rrect4`), gradients of up to 8 stops on
  any axis clipped to a rectangle or a path (`/FunctionType 3` stitching), colour glyphs; the rasterizer and sinks draw
  them all.
- **Nothing lost, nothing silent** (R5 F-01 to F-07): tables keep up to 256 columns and every extra cell (the table
  widened, with a message), a table far too wide is set in parts; more than six `::: col`s wrap onto rows of six; a
  table row taller than a page is cut between lines with its header repeated; a display formula too wide is scaled to
  fit (down to half its size), then wrapped as text, never off the page; characters that share a glyph (`-` and `‑`,
  `~` and `∼`) each copy back as themselves; long headings stay whole in the contents and bookmarks (4,096 bytes);
  unknown values, booleans and units, clamped margins and containers nested past 32 are said, and every message once.
- **Contents**: `::: banner toc_tag="第 1 章" toc_title="…"` gives a chapter's line in the contents and its bookmark
  apart from its title and its running header; inline code keeps the page's own chips under `code_theme: dark`.
- **Output of existing books** (R5 against R4, same fonts): the layout is unchanged. Two things move bytes: every SVG
  drawing is clipped to its view box (a `q … re W n … Q` around it), and an emoji is drawn from the colour emoji font
  instead of a monochrome symbol font (`examples/editorial.md`'s ✅). A book without a style sheet never meets the CSS
  layer; `[text]{.pill}` stays a capsule unless the book has one, where it is a class like any other.
- **Print CSS completed** (R6): `radial-gradient()` (circle or ellipse, the four sizes or radii, `at` a position) as
  native radial shadings; `hsl()` / `hsla()` and CSS Color 4's `rgb(r g b / a)` / `hsl(h s l / a)` (per cents, `deg`,
  `turn`, `rad`); `box-shadow` (up to four, outer and inset, blurred as Gaussian vector rings); `opacity` on an element
  and everything in it; `text-indent` (first-line and hanging); `position: absolute` from the nearest positioned
  ancestor's padding box (or the page's content box) with `z-index` (below 0 under the flow, from 0 over it, in order);
  `float: left | right` with lines wrapping beside the float and `clear`; columns (`column-count`, `column-width`,
  `columns`, `column-gap`, `column-rule`, `column-span: all`), balanced, a page of columns at a time; `background-image:
  url()` (PNG, JPEG beside the sheet, at most 32 MiB) with `background-size`, `background-position`,
  `background-repeat`, clipped to the corners; `@page :first` / `:left` / `:right` margins (a mirrored gutter for
  KDP, the text as wide as the narrowest page). `examples/print-css.md` has a second chapter of all of it; 39 classes
  renamed still give the same bytes.
- **COLR version 1 colour emoji** (R6): Windows 11's Segoe UI Emoji and every COLR v1 font are drawn from their paint
  graphs (layers, glyphs, linear and radial gradients, every transform, composites, ClipBox, PaintColrGlyph; cycles
  and broken tables refused, the version 0 layers drawn then): one form XObject a glyph of native shadings in the PDF,
  soft masks for their alphas, a picture of the same in pixels and in the studio; still `/ActualText` spans, never
  stroked. The PDF writer gains radial shadings (`apress_pdf_rect_radial`, `apress_pdf_path_radial`) and images at an
  opacity (`apress_pdf_draw_image_ex`); SVG gains `<radialGradient>`.
- **Real books** (R6 F-R6-1 - F-R6-3): SVG attribute names in any case (`viewbox`, `refx`, `markerwidth` from an HTML
  serializer); a flex item measured with its inline paddings and borders (`.cover-pill`s no longer wrap their last
  word); an inline ground on a font of deep descent (LXGW WenKai's hhea: 0.244 em) kept on the glyphs' body (0.88 em
  up, 0.18 em down) so a highlighter overlaps the lower strokes. Also fixed: `flex: 1` read its basis from an
  undefined value (R5: unequal items); a fixed `height` counted its last child's bottom margin outside it; the book's
  `**bold**` inside a styled span was lost in a book with style sheets (it is a `strong` element now, cascaded as
  if outside the span), and a span's class named `pill` or `badge` (the capsule words) took the bold of the rest of
  its text away, against the rule that no class name means anything.
- **Output of existing books** (R6 against R5, same fonts): a book without a style sheet and without emoji is laid out
  and written as before. Emoji of a COLR version 1 font (Segoe UI Emoji on Windows 11) are now its gradients (a larger
  PDF: about 20 KB an emoji drawn, once each; `examples/editorial.md`'s ✅ is the only change of the three samples
  without sheets, the rest of its pages the same pixels); with style sheets, the fixes above move what they fix (flex items
  with inline paddings, highlights on deep-descent fonts, `flex: 1` items now equal, boxes of fixed height with
  margins inside), and `@page :first` / `:left` / `:right` margins now apply.
- **`@font-face` for real** (R7 F-R7-1): R5 – R6 read every `url(...)` with its closing parenthesis, so no face ever
  opened. `src` is now a list read in order: `url('...')`, `url("...")` and `url(...)` (`format()` aside), `local()`,
  `http(s):` and `data:` passed over, `file:///C:/...` and `file:///home/...` with `%20` decoded, relative paths beside
  their sheet. Faces have `font-weight` (`normal`, `bold`, 100 – 900, a range `400 700`) and `font-style`; an element's
  face is matched after its cascade (CSS Fonts 4: style, then the weight within a range, else 400 – 500 up to 500, below
  400 lighter first, above 500 heavier first), so `<strong>`, `<em>`, headings and table heads under `body { font-family:
  ... }` take the family's bold and italic files. A second face of the list serves what the first lacks (`'Latin',
  'CJK', sans-serif`). A bold or italic face of its own is never stroked (`2 Tr`) nor slanted, in the PDF or in pixels;
  the CJK falling back from it still is. 32 faces (was 11); one file is one subset whichever rules or slots name it; a
  face that does not open is said once (`cannot load @font-face 'F': path`). Spaces take their face's width.
- **Smooth shadows** (R7 F-R7-2): a blurred `box-shadow` is one fill of its colour under a soft mask whose luminosity
  group draws the plateau, four axial strips and four radial corners of an eight-stop Gaussian profile, a little over one
  another (opaque in the mask: no seam), their shadings written once for every shadow of that profile
  (`apress_pdf_shadow`); inset ones the same inside the padding box; a box smaller than its blur keeps a plateau of
  nothing, no negative radius. Pixels and the studio compute the same field. Linear gradients of several alphas are one
  shading under a soft mask too (no more bands), in their axis's own space under `cm` (shared by every gradient of the
  same stops); the radial corners start at their centre (no inner circle: every viewer fills it alike).
- **Borders of four colours** (R7 F-R7-3): the twelve `border-{top,right,bottom,left}-{width,style,color}` (`thin` /
  `medium` / `thick`, `currentColor`, `var()`, `hsl()`), each over `border:` as the cascade says; sides of different colours
  on round corners are the ring as an even-odd clip (`apress_pdf_path_clip`: `W* n`) with each solid side's miter
  polygon in it (CSS's miter lines from the corners, no gray nub); one colour keeps the one ring of R5.
- **`overflow: hidden` that clips** (R7 F-R7-4): its padding box with the inner corners clips everything it holds —
  nested frames, grid and flex cells, banners pulled out by negative margins, text, drawings and pictures — on the page,
  in flex and grid rows and in columns, on every page a box is split over (square where the page cuts it), `q` / `Q` in
  pairs. R5 – R6's corner copying to a child's ground is gone. Negative margins now pull a box up (the largest positive
  margin plus the most negative, as CSS collapses them); `border-radius` takes per cents (of the shorter side: 50 % a
  circle or a pill).
- **The page belongs to the sheet** (R7 F-R7-5): when the style sheets have an `@page` rule, the book's built-in header,
  rule and footer are drawn only if the frontmatter asks for them (`header:`, `footer:`), at the page's own margins
  (`:left` / `:right`), and never in a margin under 18 pt; `@page` margin boxes as before. A box of nothing (a height made up,
  a padding) half a point over the page no longer opens a blank page after a full-bleed one.
- **Cards in columns** (R7 F-R7-6): the frames inside `column-count` are drawn under their text (R6 drew their grounds
  over it).
- **Anchors and links** (R7 F-R7-7): `#id` of any letter or `_` first (`#ch1`, `#front`, `#appendix`; R2 – R6 took ids from
  g to z only), a colour of three, six or eight hex digits staying a colour; every block's `#id` is an anchor (sections,
  divs, cards, tables, figures, headings in flex items and grid cells), at its own place; `::: a .x href=#id` (and
  `href=` on any container) makes the whole block a link wherever it is drawn (a contents row of flex spans); `[text](href){.a #b}`
  gives the link's own `a` element classes and an id; `a { text-decoration: none }` takes the underline away; links that
  go nowhere are said, frames' too. Without style sheets `::: div` and `::: section` now draw their blocks (R5 – R6 left
  them out).
- **Output of existing books** (R7 against R6, same fonts): `examples/showcase.md`, `design.md` and `editorial.md` give the
  same bytes. With style sheets: blurred shadows and fades of several alphas are drawn as above; `overflow: hidden` clips
  (`q … W n … Q`); sides of other colours are mitered; an `@page` rule without margin boxes drops the built-in header and
  footer; `@font-face` faces open — the reference books' sheets name the very LXGW WenKai files of the system (one subset
  as before), and a face declared `font-weight: 100 900` is a bold face of its own, so their bold is no longer stroked
  (as Chrome, which synthesizes bold only for a face lighter than 600); `examples/print-css.md` has a third chapter.
- **Builds**: `-Wpedantic` everywhere; gates of at most 375,000 / 495,000 bytes (GCC) and 395,000 / 525,000 (Clang) for
  the CLI and the studio (R7; R6's were 360,000 / 480,000 and 380,000 / 510,000, R5's 310,000 / 430,000 and 320,000 /
  460,000), 70 ms and 16 MiB for the bench. On Windows the programs no longer carry unwind tables (as on Linux):
  a debugger's or crash dump's stack walk through them is lost, nothing else. On Linux GCC links the engine with link-time optimization as
  on Windows (acuens/ui as plain objects).
- **`acuens-press-studio`**, a 60 fps desk drawn by Acuens UI 1.0.0 (pinned in `deps.lock`): contents, pages side by side,
  zoom, two pages a row, light and dark, Export PDF, and the book laid out again when it is saved or dropped on the window.
- **`libacuens_press.a`** for embedding (every symbol `apress_`), and the PDF writer usable on its own through
  `apress_pdf.h`.
