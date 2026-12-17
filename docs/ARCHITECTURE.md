# acuens/press: architecture and reference

## The pieces

```
 book.md ─► apress_parse ─► blocks and inlines ─► apress_flow ─► boxes ─► pages
               (Markdown+)        │                 (fonts, lines,          │
                                  │                  keep rules, frames)    ▼
                     apress_math (TeX) ─┐                     Page Display Tree
                     apress_chart (charts, SVG) ─┘            (items per page)
                                                                     │
                                       ┌─────────────────────────────┼──────────────────────┐
                                       ▼                             ▼                      ▼
                         apress_pdf + ttf_subset + deflate     apress_sink callbacks   own rasterizer
                            (true vector PDF 1.7)             (the studio: aui_cmd_list)   (RGBA, PNG)
```

| file | what it holds |
| --- | --- |
| `include/apress_pdf.h`, `src/apress_pdf.c` | the PDF writer: objects, fonts, text, paths, images, outlines, links, the cross-reference table |
| `src/apress_ttf_subset.c` | TrueType / TTC parsing, glyph outlines, the subsetter, the ToUnicode CMap, colour glyphs (COLR / CPAL, CBDT / CBLC, sbix), UTF-8 |
| `src/apress_deflate.c` | Deflate (RFC 1951) both ways, zlib framing, CRC-32, Adler-32, PNG reading and writing |
| `src/apress_core.h` | what the three boundary files share; nothing of the engine |
| `include/acuens_press.h` | the engine's public API |
| `src/apress_parse.c` | the arena, lint messages, the frontmatter, blocks, inlines, code tokens |
| `src/apress_math.c` | sqrt, sin, cos, atan2, log, exp without libm; the TeX parser and box layout |
| `src/apress_chart.c` | declarative charts and the SVG subset (groups, transforms, markers, gradients, CSS), as paths and text |
| `src/apress_css.c` | the print CSS layer: sheets, selectors, the cascade, `var()`, `calc()`, computed styles, `@page` |
| `src/apress_flow.c` | themes, fonts and fallback (colour emoji first for emoji), line breaking, blocks to boxes, CSS boxes, pagination, decoration |
| `src/apress_render.c` | the page walker and its three outputs; the self-test |
| `src/apress_epub.c` | 1.1: the laid-out book as EPUB 3.3: the OCF ZIP, chapters and anchors, XHTML, SVG, sheets, fonts, the package |
| `src/apress_os.c` | files (UTF-8 paths, wide APIs on Windows), mapping fonts, finding fonts, clocks, memory |
| `src/apress_cli.c`, `src/apress_studio.c` | the two programs |

The PDF boundary (`apress_pdf.c`, `apress_ttf_subset.c`, `apress_deflate.c`) includes only
`apress_core.h`, `apress_pdf.h` and the C library, and names nothing of the parser, the layout or
Acuens UI: `test/pdf_seam_test.c` builds it alone and `test/audit.py` checks both rules.

Every global symbol of the library starts with `apress_`; everything else is `static`. All
mathematics comes from `apress_math.c` and `apress_core.h` (no `<math.h>` anywhere), and every
float expression is evaluated in a fixed order (`-ffp-contract=off`): the same book gives the
same layout and the same PDF bytes with every compiler, given the same font files (on another
machine: `--font`, `--mono`, `--emoji-font` and `--no-system-fonts`).

## PDF 1.7 as written

Objects 1 to 4 are fixed: 1 the catalog (`/Pages 2 0 R`, `/Outlines` and `/PageMode
/UseOutlines` when there are headings, `/Lang`, `/ViewerPreferences << /DisplayDocTitle true
>>`), 2 the page tree, 3 the resources every page shares, 4 the document information. Then, per
page, the page and its content stream; per font, five objects; images, link annotations and
outline items as they come.

- **The page tree**: up to 64 pages, flat under the root `2 0 R`. More, and it is balanced (ISO
  32000-1 7.7.3): nodes `<< /Type /Pages /Parent … /Count … /Kids […] >>` of at most 64 kids,
  every page at the same depth, its `/Parent` its node (a thousand pages: 16 nodes under the
  root; a million: three levels), so that a viewer opening any page reads a few nodes.

- **Content streams** are Flate-compressed; numbers are written with at most three decimals
  and no exponent. Coordinates are given with the origin at the top left in points and turned
  into PDF's bottom-left space when written.
- **Colours and transparency**: RGB fill and stroke; an alpha below 255 selects an ExtGState
  `/G<n> << /ca … /CA … >>` from a table shared by the whole document.
- **Rounded rectangles** use four cubic arcs with k = 0.55228475, one radius or four of their
  own (`apress_pdf_rect_r4`, `apress_pdf_clip_rrect4`; radii too long for a side scaled down
  together, as CSS does); clips are rectangles or rounded rectangles inside `q` … `Q`.
- **Gradients** (`apress_pdf_rect_gradient`): an axial shading object per rectangle, `<<
  /ShadingType 2 /ColorSpace /DeviceRGB /Coords [x0 y0 x1 y1] /Function << /FunctionType 2
  /Domain [0 1] /C0 [r g b] /C1 [r g b] /N 1 >> /Extend [true true] >>`, its axis left to right,
  top to bottom or corner to corner in page space, listed as `/Sh<n>` under `/Shading` in the
  shared resources and painted as `q <the rounded rectangle> W n /Sh<n> sh Q`. R5's
  (`apress_pdf_rect_gradient_ex`, `apress_pdf_path_gradient`): 2 to 8 stops on any axis, three
  or more a `/FunctionType 3` stitching function (`/Bounds`, `/Encode [0 1 …]`) over
  `/FunctionType 2` pieces, clipped to a rectangle of its own corners or to any path. Stops of
  one alpha are one shading at that alpha; stops of several (a hard stop to `transparent`, CSS's
  highlight, a fade) are, since R7, one shading under a soft mask of their alphas (below), drawn in
  the axis's own space (0 0 to 1 0 under `cm`) so that every gradient of those stops shares its two
  shadings and its mask: R1 - R6 painted bands, each at the alpha of its two stops.
  R6's radial ones (`apress_pdf_rect_radial`, `apress_pdf_path_radial`): `/ShadingType 3` from
  the circle (x0, y0, r0) to (x1, y1, r1), the same stop functions (one builder makes both
  kinds), in the gradient's own space taken onto the page by a matrix (`cm` in the clip: an
  ellipse is a scaled circle); stops of several alphas are painted through a soft mask, an
  ExtGState `/M<n>` whose `/SMask` is a luminosity group (`/CS /DeviceGray`) painting the same
  shading in gray (the alphas), the colours' shading with a transparent stop taking each
  neighbour's colour (premultiplied, as CSS and COLR interpolate: no dark fringe). An image may be
  drawn at an opacity, clipped to corners of their own (`apress_pdf_draw_image_ex`).
- **R7: clips of a path and box-shadows.** `apress_pdf_path_clip` makes the open path the clip
  (`W* n` even-odd, or `W n`). `apress_pdf_shadow` draws a blurred shadow as one fill of its colour
  (its alpha by `ca`) under a soft mask whose luminosity group paints, in gray, the value beyond the
  fade (an inset shadow's 1 over its box), the plateau, four strips (an axial shading from the
  plateau's edge out, under `cm`) and four corners (a radial one from each corner's centre, the
  plateau's arc then the profile: no inner circle, which some viewers leave empty), each a little
  over the next: opaque in the mask, so no seam shows where they meet. Shadings made for a shared
  space (`shade(..., share)`) are written once for every gradient and shadow that draws them,
  their soft masks too; R1 - R6's shadings are written as ever.
- **Dashes**: `[on off] 0 d` for lines and, with `apress_pdf_path_dash`, for paths.
- **Text** is `BT /F<n> size Tf … <hex> Tj ET` with two-byte glyph ids (Identity-H). Italic is
  a 12° slant in the text matrix when the font has no italic; bold is the outline stroked as
  well as filled (render mode 2) when it has no bold, unless `font_synthesis: none`: then no
  text is ever in render mode 2. Letter and word spacing use `Tc` / `Tw`.
  A turned text (`apress_pdf_text_rotate`, SVG's `rotate()`) is a rotation in its text matrix,
  then the slant. In a font with colour glyphs, each colour glyph is a span `/Span <<
  /ActualText <FEFF…> >> BDC … EMC` (the code point, and U+FE0F when it follows): COLR layers
  are its glyph ids in one text object, each in its palette colour (0xFFFF: the text's) and
  never stroked; a CBDT or sbix picture is an image of it.
- **Fonts**: a Type0 font with `/Encoding /Identity-H`, its CIDFontType2 descendant with
  `/CIDToGIDMap /Identity` and a `/W` array of every glyph's advance, a FontDescriptor (flags,
  bounding box, ascent, descent, cap height, x height, italic angle) with `/FontFile2` (the
  subset, `/Length1` its size), and a ToUnicode CMap. The base font is `ABCDEF+PostScriptName`,
  the six letters derived from a hash of the subset.
- **Images**: `/XObject` with `/Width`, `/Height`, `/BitsPerComponent 8`, RGB Flate data and,
  when any pixel is not opaque, a DeviceGray `/SMask`; JPEG files go in unchanged with
  `/DCTDecode` (their size and components read from the SOF marker).
- **Outlines**: a tree of `/First /Last /Prev /Next /Parent /Count` with `/Dest [page /XYZ 0 y
  null]`; titles are UTF-16BE strings with a byte order mark.
- **Links**: `/Annot /Subtype /Link` with `/Border [0 0 0]`, either `/Dest` (a heading, a
  footnote, a contents line) or `/A << /S /URI /URI (…) >>`.
- **The end**: `xref` with one 20-byte entry per object (offsets exact, checked before
  writing; 64-bit, ten digits: up to 9 999 999 999 bytes), `trailer << /Size /Root 1 0 R /Info 4 0 R /ID [<…> <…>] >>`, `startxref`, and
  `%%EOF` as the last line (ISO 32000-1 7.5.5), written as it is: the writer's own formatter reads `%%` as one `%`.
  The `/ID` is a 128-bit hash of everything written before it; deterministic documents have no
  dates (or the dates of `SOURCE_DATE_EPOCH` / `apress_pdf_opts.timestamp`).

## TrueType subsetting

A font is mapped from disk, never copied. The table directory (and, in a collection, the
face's own directory) is read with every offset checked against the file; `cmap` formats 4 and
12 give the glyph of a code point, `hmtx` its advance, `glyf` / `loca` its outline (simple
glyphs, and composite ones followed eight deep with their transforms).

The subset keeps glyph 0 (`.notdef`), every glyph drawn, and the components of the composite
ones, renumbered 0, 1, 2 … in the order first used, so the PDF's CIDs are the new glyph ids.
Composite glyphs have their component ids rewritten. The new font has `glyf`, `loca` (short
or long, as needed), `hmtx`, `hhea` (the metric count), `maxp` (the glyph count), `head`
(`indexToLocFormat`, `checkSumAdjustment`), `post` (format 3) and a `cmap` made of runs of
consecutive code points drawn by consecutive glyphs: format 4 (3, 1) while every code point is
in the BMP and its 16-bit length holds (8,189 runs), format 12 (3, 10) beyond; every table is
padded to four bytes and its checksum recomputed. The ToUnicode CMap maps each new id back to
its UTF-16 text, in `beginbfchar` blocks of at most 100 entries. A text call with nothing
visible to draw (an empty string, invisible code points only) writes no text object and leaves
its font unused.

## Deflate

The compressor keeps a 32 KB window with hash chains (three-byte hashes, chain length and
lazy matching by level), and writes stored, fixed or dynamic-Huffman blocks, whichever is the
smallest; Huffman code lengths are limited to 15 (7 for the code-length code). The
decompressor checks every length and distance and the output limit. PNG reading takes every
colour type (grey, palette, grey with alpha, RGB, RGBA) at the bit depths PNG allows, with
`tRNS` transparency, not interlaced, at most 16 megapixels; writing chooses for every row the
filter whose bytes have the smallest sum of magnitudes.

## The book: Markdown+

### Frontmatter

An optional block between two `---` lines at the top, `key: value` per line (quotes optional):

| key | value |
| --- | --- |
| `title`, `subtitle`, `author`, `date` | the book's; shown on the cover and in the PDF information |
| `page` | `A4` (595.28 × 841.89 pt, the default), `A5`, `Letter`, `16:9` (960 × 540 pt) or `W x H` in `mm`, `in` or `pt` |
| `margin` | one length in `mm`, `cm`, `in` or `pt` (default `20mm`; top and bottom 1.08 times it, 0.9 in landscape); or two (top and bottom, the sides), three (top, the sides, bottom) or four (top, right, bottom, left) as in CSS, each exact; a side over a third of the page's width, a top or bottom over a quarter of its height is clamped there, with a message |
| `font_size` | the body size, 7 - 28 pt (`10pt`, `10.3`); default 10.5 pt on A4 and Letter, 9.5 on A5, 13 or 15.5 on slides |
| `line_height` | the body's leading, 1.1 - 2.6 (default 1.78) |
| `density` | `default`, `compact`: the publishing scale, see Layout |
| `font_synthesis` | `stroke` (default): bold drawn by stroking the outline as well (render mode 2) when the font has no bold; `none`: never, in the PDF or in pixels; a paragraph's, list item's, table cell's or footnote's `**bold**` then takes a deeper ink (the primary when darker than the ink, else `#0F172A`; white on a dark theme, a dark card or a banner; a goal's amber stays) |
| `theme` | `paper` (default), `print`, `dark` |
| `toc` | `true`: a table of contents after the cover |
| `number_headings` | `true`: 1, 1.1, 1.1.1 … before the headings, in the contents and the bookmarks |
| `equation_numbers` | `true`: (1), (2) … after display formulas without a `\tag` |
| `header`, `footer` | templates, see below; `none` removes one |
| `font`, `mono` | a font file for the body or code, relative to the book |
| `emoji_font` | a colour emoji font (COLR / CPAL, CBDT / CBLC or sbix) instead of the system's |
| `style` | print style sheets, relative to the book, separated by commas (see Print CSS) |
| `lang` | `zh…` or `ja…` for Chinese labels (目录, 图); otherwise the title's script decides |
| `primary` | the brand colour (default: the ink): solid table heads, default banners |
| `accent` | the theme's accent, and with it the links, the highlight, list numbers and H2 bars |
| `page_bg`, `card_bg` | the page (painted unless `#FFFFFF`, which leaves a clean white page) and the cards and figure frames |
| `ink`, `ink2`, `line` | the text, the secondary text, the rules |
| `code_theme` | `auto` (default), `light`, `dark`: fenced code on a dark card even in a light book (`#11161C`, frame `#283340`, text `#E2E8F0`, keywords `#7DD3FC`, types `#5EEAD4`, strings `#FCD34D`, comments `#8B9BAE`, numbers `#F4B982`) |
| `heading_style` | `plain` (default), `bar`: a 3.5 pt accent bar before every H2, its title 9 pt in |
| `table_style` | `minimal` (default), `solid`: the head row in `primary` with white bold text, a 0.5 pt grid, rows striped with `primary` at 5 % |
| `figure_frame` | `true`: a figure and its centred caption in a round `card_bg` box with a 1 pt border and a dashed rule between them |
| `toc_depth` | `1`, `2` or `3` (default): the deepest heading in the contents and the bookmarks |
| `toc_style` | `plain` (default), `pill`: a chapter's first part (`第 1 章`, `前言`, the words before ` · ` or `:`) in an accent capsule, page numbers in bold monospaced digits; `tag`: the same in labels of 4 pt corners with a 0.6 pt border (a short CJK first word, `附录 …`, too), tight lines (level 1: 1.58 em; level 2: 0.86 em at 1.48). `pill` and `tag` draw a 1.8 pt `primary` rule under the title |
| `toc_subtitle` | a line under the contents' title (0.88 em, `ink2`); `::: toc text` gives one too |
| `strong_mark` | `true` (the accent) or a colour (`"#0F766E"`): `**bold**` underlaid with it at 13 % in paragraphs, list items, cards and callouts (not in banners, headings, table heads, card titles) |

Colours are `#rgb`, `#rrggbb`, `#rrggbbaa`, `rgb(r, g, b)` or `rgba(r, g, b, a)`; a gradient is two
colours, `#a,#b` or `#a #b`. A token set to something else is a lint message and the theme's
value stays.

Header and footer templates hold up to three parts separated by `|` (left, centre, right; a
single part is centred, two are left and right) with `{title}`, `{subtitle}`, `{author}`,
`{date}`, `{chapter}` (the first-level heading in effect at the top of the page), `{page}` and
`{pages}`. The defaults are `{title}|{chapter}` and `{page} / {pages}`; the cover has neither.
A part longer than 0.48 of the width is cut, except the right one of `left|right` or
`left||right` (an empty middle): it has the room the left one leaves, 18 pt apart. The pages of
the contents are headed with their label (目录 / Contents), never with the chapter before them.

### Blocks

- `#` to `####` headings (deeper levels count as `####`), with an optional `{#id}` anchor;
  otherwise the anchor is a slug of the text (Chinese kept, `-2`, `-3` … when repeated).
  `{.notoc}` (or `{notoc}`, `{#id .notoc}`, `{#id} {.notoc}`) sets a heading but leaves it out
  of the contents and the bookmarks.
- Paragraphs; a line ending in two spaces or a backslash breaks the line.
- Lists with `-`, `*`, `+` or `1.` / `1)`, nested by indentation, task items `[ ]` and `[x]`.
- Quotes `>`, with lazy continuation lines.
- Fenced code with ```` ``` ```` or `~~~` and a language (`c`, `python`, `bash`, `json`,
  `sql`, `js`, `rust` and their usual aliases are coloured: keywords, types, strings,
  comments, numbers); code indented by four spaces.
- GFM tables with `:--`, `:-:` and `--:` alignment; up to 256 columns, a table wider than the
  page set in parts, each as many columns as fit, every cell kept; a cell's line taller
  than a page cut.
- `{.a #id widths=20,30,50}` alone on the line before a table, a list, a quote, a paragraph or a
  fenced code block: classes and an id for the style sheets (`widths=`: a table's column shares).
- `---` (a rule), `---pagebreak---` (also `\pagebreak`, `\newpage`, `<!-- pagebreak -->`).
- `{{toc}}` (also `[toc]`, `[[toc]]`): the table of contents here.
- `$$ … $$` display formulas, on one line or several, with `\tag{…}`, `\notag`, `\nonumber`.
- `![description](image.png)`: a PNG or JPEG next to the book, centred and scaled to fit.
- `[^id]: text` footnote definitions (continued by lines indented two spaces or more).

### Containers

`:::` opens a container, a line of `:::` alone closes it; they nest.

| container | what it makes |
| --- | --- |
| `::: note` · `tip` · `important` · `warning` · `caution` (`info`, `danger`) `[bg=…] [bar=…] [icon=none] [title]` | a callout: a tinted card with a coloured bar, an icon and a title (by default its kind, in the book's language); a long title wraps; `icon=none`: the title alone, on the text's left edge |
| `::: banner [bg=#a[,#b]] [kicker="…"] [kicker_color=#c] [goal_bar=#c] [header="…"] [toc_tag="…"] [toc_title="…"]` | a chapter's opening: a round dark box (gradient corner to corner), never split; its `#` title white at 19 pt (1.75 em compact) and still an H1 (contents, bookmarks, `{chapter}`, its anchor), its paragraphs `#CBD5E1`; `header=`: the chapter's running header instead of its title; `toc_tag=` and `toc_title=`: its line in the contents and its bookmark as `tag · title` (the tag in a capsule or label with `toc_style: pill` or `tag`) |
| `::: goal` | in a banner: white at 9 % with the `goal_bar`, its bold `#FCD34D`; elsewhere an accent box |
| `::: toc [subtitle]` (empty, or alone on its line) | the contents here (cover, preface, contents, chapter one), the subtitle under the title; `toc: true` then adds none after the cover |
| `::: card [key=value …] [title]` | a rounded card with a border. Keys (values with spaces in quotes): `head=#a[,#b]` a bar across the top in that colour or gradient, the title white on it; `badge=…` a capsule on the head's right (on the card's top right without a head); `bar=#c` a 3.8 pt bar on the left; `top=#c` a 3.5 pt bar on top; `bg=#a[,#b]`, `border=#c`; `align=center`; `dark=true` (card `#11161C`, head `#1A222C`, border `#283340`, badge `#5EEAD4`, the head's badge teal on a faint teal ground; its code dark and on the card itself: no frame or ground of its own, in line with the title, no language badge under a title bar). Columns nest inside |
| `::: columns [align=top]` holding `::: col [weight]` | columns side by side, equal or by weight, their cards as tall as the tallest (`align=top`: their own heights); more than three are narrow, more than six go on in rows of six, taller than a page they are set one after the other (each with a message) |
| `::: div [.a .b #id]`, `::: section …`, `::: .a .b` | an element of that tag, classes and id for the style sheets, holding blocks; nothing of its own without them |
| `::: style` | CSS read as a style sheet after the others (the text is not shown) |
| `::: table [.a #id]` | no box of its own: its classes and id go to the table it holds (`table.a td` matches) |
| `::: figure [caption]` | a centred figure with a numbered caption (图 1 / Figure 1); a caption that starts with its own number (`图 1-1 …`, `图1 …`, `Figure 2.3 …`, `Fig. 4 …`) keeps it, in the accent, and gets none added |
| `::: svg [viewbox=W H]` | a vector drawing, see below; `::: svg fullbleed` (or `fullpage`) a page of its own, the view box onto the whole page, no header or footer |
| `::: chart` | a chart, see below |
| `::: cover` | the cover page: `title:`, `subtitle:`, `author:`, `date:`, `badge:` lines (the frontmatter's by default) and a description; no header or footer. With `bg: #a [#b]` a full-bleed cover: `top_left:`, `badge:` (`badge_color:`), `kicker:` (`kicker_color:`), `title:` (34 pt, wrapped), `subtitle:` (inline Markdown, its bold in `highlight_color:`), `pills: a \| b \| c`, a `::: svg` (or an image) inside drawn in a glass box between the title and the footer, `footer_left:`, `footer_sub:`, `footer_right:`, `footer_right2:` (when the left ones would run under the right ones they wrap in the room left of them, 16 pt apart, the right ones in a third of the width at most, the footer raised by its extra lines), `pill_radius:` (0 - 20 pt: the labels' corners instead of round ends), `kicker_spacing:` (`true` for 1.2 pt, or points: letters spaced out) |

### Inlines

`**bold**`, `*italic*`, `` `code` `` (a capsule in the monospace font), `==highlight==`,
`==@teal:Call==` (also `@red`, `@amber`, `@blue`, `@navy`, `@green`, `@gray`, `@purple`, or
`==#0F766E:Call==`: a capsule of that colour at 15 % with a crisp border and bold text;
`[text]{pill}` in the accent, `{pill @amber}` or `{pill #7C3AED}`, `[text]{badge}` in slate; a
capsule stays on one line unless its column is narrower than it, and a table column is at
least as wide as its capsules), `[text]{.a .b #id}` (a `span` for the style sheets; `{#B91C1C}`
or `{color=#B91C1C}` a colour), the code chip with a 0.45 pt border,
`~~strike~~`, `[text](https://…)`, `[text](#anchor)`, `<https://…>`, `[^id]` footnote
references, `$…$` formulas, backslash escapes. Unclosed markers are text.

## Layout

**Fonts.** The body and monospace fonts are given (`apress_options`, `--font`, `--mono`,
`font:`, `mono:`) or found on the system, LXGW WenKai GB Screen and LXGW WenKai Mono GB Screen
first; fallback fonts are opened only when a character needs one. Every code point is drawn
by the first font that has it.

**Lines.** Inline content becomes atoms: a Latin word, one CJK character, a space, a formula,
a footnote mark. Lines are filled greedily under the CJK rules: closing punctuation
(，。、；：？！」』）》 …) never starts a line and opening punctuation (「『（《 …) never ends
one; a quarter em separates ideographs from Latin letters and digits; a word longer than the
line breaks where it must. Justified lines share their slack between spaces (weight 3) and
the gaps around CJK characters (weight 1); the last line of a paragraph stays ragged. No rivers:
in a container narrower than 65 % of the text width (columns, cards side by side) paragraphs
are ragged right, and a line whose spaces would each grow by more than 0.45 em (a short word
before a long URL) is left as it is.

**Boxes.** Every block becomes boxes — a line, a table row, a code line, a figure — each with
the space above it and how it may break: a heading keeps with what follows; the first two and
the last two lines of a paragraph stay together; a card, a callout, a formula, a figure or a
code block of up to a page stays on one page; a table row may not be cut, and the rows after
a break get the header row again. Frames (cards, callouts, code, quotes) are drawn behind
their boxes page by page, with their padding repeated where they continue.

**Pages.** Boxes are placed greedily; when the next one does not fit, the break moves back
over the keep rules (never past the page's first box). Footnotes are laid out once and placed
at the bottom of the page of their first reference, under a short rule; the room they take is
counted before a line is placed. The table of contents is laid out before pagination with the
room its page numbers need, filled in afterwards, and every line is a link: two passes, the
same result every time.

**Density.** `density: compact` sets every component on the publishing scale (em: the body
size): paragraphs 0.40 apart (0.55), lists 0.35 before and after (0.55, 0.6) and 0.22 between
items; H2 1.30 em with 1.25 above and 0.45 below (1.42, 1.5, 0.7), H3 1.07 em with 0.90 and
0.32 (1.18, 1.1, 0.45); a banner padded 0.85 / 1.35 em (1.19 / 1.4), its kicker 0.83 em, its H1
1.75 em (19 pt), its text 0.95 em at 1.56, nothing above it and 0.90 below; its goal padded
0.45 / 0.85 em, text 0.87 em at 1.50; callouts 0.93 em at 1.60, titles 0.99 em, padded 0.62 /
0.95 em, 0.65 apart; cards 0.91 em at 1.56, padded 0.62 / 0.88 em, a head 0.45 em with a 0.94 em
title; table cells 0.88 em at 1.50, padded 0.48 / 0.62 em, 0.70 apart; code 0.80 em at 1.54,
padded 0.68 em; figure frames 0.65 em, captions 0.86 em; columns 0.95 em apart. A single-line
chapter banner (kicker, title, two lines, a goal) stays under 155 pt.

## Mathematics

The parser builds nodes; the layout follows TeX's spirit: four styles (display, text, script,
scriptscript), the math axis, fraction rules, script shifts, limits above and below in display
style, the inter-atom spacing of ord, op, bin, rel, open, close, punct and inner.

| kind | commands |
| --- | --- |
| fractions | `\frac`, `\dfrac`, `\tfrac`, `\cfrac`, `\binom` |
| roots | `\sqrt{x}`, `\sqrt[n]{x}` |
| scripts | `^`, `_`; `\limits`, `\nolimits` after a big operator |
| big operators | `\sum \prod \coprod \int \iint \iiint \oint \bigcup \bigcap \bigoplus \bigotimes \bigvee \bigwedge` |
| functions | `\sin \cos \tan \cot \sec \csc \arcsin \arccos \arctan \sinh \cosh \tanh \coth \log \ln \lg \exp \det \dim \ker \deg \gcd \arg \hom \Pr`; with limits: `\lim \liminf \limsup \max \min \sup \inf \argmax \argmin`; `\operatorname{…}` |
| delimiters | `\left … \right` with `( ) [ ] \{ \} | \| \langle \rangle \lfloor \rfloor \lceil \rceil .`; `\big \Big \bigg \Bigg` and their `l` / `r` forms |
| environments | `matrix`, `smallmatrix`, `pmatrix`, `bmatrix`, `vmatrix`, `Bmatrix`, `Vmatrix`, `cases`, `aligned`, `align`, `array`, `gathered`, `split` |
| text and fonts | `\text`, `\textrm`, `\textbf`, `\textit`, `\mbox`, `\mathrm`, `\mathbf`, `\mathit`, `\mathsf`, `\mathtt`, `\boldsymbol`, `\bm`, `\mathbb`, `\mathcal`, `\mathscr`, `\mathfrak` |
| accents | `\hat \bar \vec \tilde \dot \ddot \overline \underline \widehat \widetilde` |
| spaces | `\,` `\:` `\>` `\;` `\!` `\ ` `\quad` `\qquad` `\thinspace` `\enspace` |
| styles | `\displaystyle`, `\textstyle`, `\scriptstyle` |
| symbols | Greek (`\alpha` … `\omega`, `\Gamma` … `\Omega`, `\varepsilon` …), relations (`\le \ge \ne \approx \equiv \sim \propto \in \subseteq \to \Rightarrow \iff \mapsto` …), operators (`\pm \times \div \cdot \circ \oplus \otimes \cup \cap \wedge \vee` …), and `\infty \partial \nabla \forall \exists \emptyset \hbar \ell \aleph \prime \ldots \cdots \vdots \ddots \therefore` … (163 names) |

Big operators, radicals, stretched delimiters and accents are vector paths, so a font that
lacks a mathematical symbol never shows a box. Anything malformed — an unclosed brace, an
unknown environment, `\left` without `\right`, a hundred nested fractions — is set as plain
text with a lint message; recursion stops at 48 levels and every loop makes progress.

## Charts

```text
::: chart
type: line            # line | area | bar | scatter
title: Call Option Payoff at Expiry (K = 100, Premium = 8)
xlabel: Underlying Price S_T
ylabel: P&L (USD)
zero_line: true       # a bold line at y = 0
legend: true          # the default; false hides it
labels: true          # the values above the points or bars
height: 220           # points; otherwise from the width
ymax: 40              # ymin / ymax: values the y axis reaches at least (data is never cut)
x: 70, 80, 90, 100, 108, 120, 130, 140
series "Long Call" #A84C12: -8, -8, -8, -8, 0, 12, 22, 32
series "Short Call" #1F5E4B: 8, 8, 8, 8, 0, -12, -22, -32
:::
```

`x:` holds numbers (placed to scale) or names (in equal slots); without it the points are 1,
2, 3 …. A series' colour is optional (the theme's palette otherwise); at most 8 series of 512
points. Ticks are nice numbers (1, 2, 2.5 or 5 times a power of ten), the grid is dashed, the
legend sits at the top; every mark is a path and every label is text.

## The SVG subset

`::: svg viewbox=W H` (or `x y W H`, or an `<svg viewBox="…">` element inside) scales the
drawing to the text width, and the view box clips what is drawn (an `IT_CLIP` around it).
Elements are read with a stack of states 16 deep: `<svg>`, `<g>` and `<a>` pass on to what they
hold the paint (`fill`, `stroke`, `stroke-width`, `stroke-dasharray`, round `stroke-linecap` /
`stroke-linejoin`, `opacity`, `fill-opacity`, `stroke-opacity`), `color` (for `currentColor`),
the font (`font-family` with `mono` in it, `font-size`, `font-weight`, `text-anchor`,
`xml:space`) and a 3 × 2 matrix composed with their own `transform` (`translate`, `scale`,
`rotate(a [cx cy])`, `matrix`, chained; any other verb is said and left out). Shapes are built
in their own coordinates and taken through the matrix when they are drawn; a text's origin goes
through it, its size by the matrix's scale and its runs turned with it. Elements: `path`
(`M L H V C S Q T A Z`, absolute and relative, compact numbers; arcs become cubic Béziers of at
most 90°, quadratics cubics), `rect` (`rx`, `ry`), `circle`, `ellipse`, `line`, `polyline`,
`polygon`, `text` (runs of white space one space and none at its ends, unless
`xml:space="preserve"`; XML entities decoded). `<defs>` is a group drawn nowhere; up to 32
`<marker>`s (`viewBox`, `refX` / `refY`, `markerWidth` / `markerHeight`, `markerUnits`,
`orient` auto, auto-start-reverse or an angle) are drawn again, their own elements in their own
state, at `marker-start` and `marker-end` along the path's ends; up to 32 `<linearGradient>`s
(`x1` … `y2` in the bounding box or `userSpaceOnUse`, 8 `<stop>`s, `stop-color`,
`stop-opacity`, attributes or `style`) and (R6) `<radialGradient>`s (`cx`, `cy`, `r`, the focus
`fx`, `fy`, `fr`; the bounding box as a unit square, an ellipse when it is not square, or the
user space through the element's matrix) fill with `url(#id)` as a native shading clipped to the
shape. Attribute names are read in any case (R6: an HTML serializer writes `viewbox`, `refx`,
`markerwidth`, `gradientunits`, `<lineargradient>`), their values (ids, `url(#id)`, classes)
as they are. Colours: `#rgb`, `#rrggbb`, `#rrggbbaa`, `rgb()`, `rgba()`, CSS's names, `none`,
`currentColor`, and the theme's own (`ink`, `ink2`, `muted`, `line`, `card`, `page`, `accent`,
`green`, `red`, `blue`). At most 4000 elements and 100 000 path points.

With style sheets a property is looked for in the element's `style=""`, then in the sheets'
rules for its tag and classes (`.node { fill: var(--brand) }`), then in its attribute; `var()`
is expanded with the custom properties of the `::: svg` element (inherited down the book, as
CSS does) and `currentColor` is that element's `color`.

## Print CSS

`apress_css.c` reads the sheets in the cascade's order: the user agent's (HTML's own looks,
below every author rule), then `style:` in the frontmatter, `--style` (`apress_options
.style_paths`), and the book's `::: style` blocks. A sheet is read whole: comments out (strings
kept), `@charset`, `@import` (said: name each sheet), `@namespace`, `@media print` and `all`
(`screen` skipped), `@font-face` (R7: its `src` list read in order, the first local `url()` kept:
`file:///` with `%20` decoded and paths relative to the sheet, `local()`, web and `data:` passed
over; its `font-weight`, a range too, and `font-style`; up to 32 faces in the font slots 13 - 44,
one file one slot), `@page`
(`:first`, `:left`, `:right`, named pages, margins, `size`, the six margin boxes with
`content`, `counter(page)`, `counter(pages)` and CSS's escapes), and rules of selector lists:
compounds of `*`, a tag, classes, an id, pseudo-classes (`:root`, `:first-child`,
`:last-child`, `:only-child`, `:nth-child()`, `:nth-last-child()`, `:not()`; the dynamic ones
never match) and pseudo-elements (`::marker`, `::before`, `::after`), joined by the four
combinators. A declaration's property is found in one list (`PROPS`): those the layout reads,
then those accepted and left alone (`print-color-adjust`, `border-collapse`, SVG's presentation
properties kept for the drawings' classes); any other name is said once and left out.

A computed style is made per element: the inherited properties copied from the parent, the
others from the initial style, then the matching declarations in the cascade's order
(`!important`, then the author's over the user agent's, specificity, order). Custom properties
are taken first and inherit; `var(--x, fallback)` is expanded 8 deep, `calc()` reads sums of
products of lengths and per cents; `inherit`, `initial`, `unset`, `revert` copy a property's
own fields (a table, `PR[]`, says which). Lengths: `pt`, `px` (3/4 pt), `mm`, `cm`, `in`, `em`,
`rem`, `ex`, `%`; colours as in SVG, and (R6, in `apress_color`) `hsl()` / `hsla()` by W3C's HSL to
sRGB, the CSS Color 4 forms `rgb(r g b / a)` and `hsl(h s l / a)`, channels and alphas in per
cent, hues in `deg`, `turn`, `rad`, `grad`; `linear-gradient()` with its angle or side or corner
and `radial-gradient()` (a circle or an ellipse, `closest-side` ... `farthest-corner` or radii,
`at` a position: the unit circle under a matrix of the radii at the centre, so that an ellipse is
a scaled circle), 2 - 8 stops spread as CSS spreads them, placed by per cents or lengths.

The layout (`apress_flow.c`, the `css_` functions) sees the book as `html > body > blocks`, each
block an element of its HTML tag with the classes and id the manuscript gave it; a built-in
container without classes keeps its own look (its contents CSS elements again). A box has its
margins (collapsing into the space before the next: R7 the largest positive one plus the most
negative), borders, padding, ground (a colour or a gradient), corners (R7: per cents of the
shorter side) and `overflow: hidden`; `width`, `max-width`, `height`, `min-height`, `box-sizing`;
`page` (a named page: a page of its own, its margins, its margin boxes), `break-*`;
`position: relative`.

R7 makes faces, shadows, borders and clips what a browser prints. **Fonts**: `font-family` is kept
as written (inherited) and matched once the element's weight and style are known
(`resolve_face`, CSS Fonts 4: the style, then a weight within a face's range, else from 400 to 500
up to 500, below 400 the lighter, above 500 the heavier first); the first family with a face that
opens and the next one make a role of their own (`apress_combo`: the two slots, what bold and
italic each has of its own, monospace or body after them). `apress_font_for` tries the first
face, the second, then the role's kind and the fallbacks; a run in a face of its own bold or
italic loses `IF_BOLD` / `IF_ITALIC`, so neither the PDF (`2 Tr`, the 12° slant) nor the
rasterizer synthesizes over it, while the CJK of the same `strong` in a single-weight face still
is. **Borders**: the twelve longhands set a side's width, style and colour; sides of one colour
make the one even-odd ring of R5 (its widths its own), sides of several colours make the ring a
clip of a path (`IT_CLIP` with `IF_PATH`: `W* n`) and each solid side a polygon in it from its
outer corners back along the corners' miter lines (CSS's: the outer corner through the inner
one, a side of no width giving the whole arc to the other), each line cut where it would pass
the box's split between opposite sides. **Clips**: an `overflow: hidden` frame records, wherever it
is drawn (a page, a merged flex or grid row, a band of columns), the clip of its padding box with
its inner corners (none where the page cuts it); the frames inside it and the items of every box
in it are drawn within it, the open clips changed box by box as a stack (`clip_to`; `walk_page`
on the page), so `q` / `Q` pair on every page.

R6 completes the box. **`opacity`** multiplies every paint's alpha of the element and all it
holds: the open elements' opacities are kept multiplied in the layout context (`lctx.tr`, 1 - the
product), every box added takes it (its colours, gradient stops, pictures), a frame keeps the one
it was opened under; a list laid out apart starts again at 1 and the box it is merged into takes
the outer one, so that no paint is faded twice. **`box-shadow`** (up to four, the first on top) is
drawn with the frame: an outer one under the ground, a rounded rectangle offset and spread; an
inset one over the ground, clipped to the padding box. R7: blurred, it is one item: a plateau (the
shape less the blur, or less half its shorter side when smaller: a box under its blur never
reaches the full colour) and a fade of that much and the blur again, the alpha at a distance out
of the plateau an eight-stop profile of a Gaussian of sigma blur / 2 (a logistic tail, normalized
to the full colour and to none at its ends); the PDF draws it as `apress_pdf_shadow` (a fill under
a soft mask of native shadings, see the PDF section), the sinks pixel by pixel from the same
field. **`background-image: url()`** loads a PNG or JPEG beside the sheet (at
most 32 MiB; http, https and data: are said and left out) and draws it over the ground, clipped
to the corners: its size (auto at 96 pixels to the inch, `cover`, `contain`, lengths with one
`auto`), its place in the padding box (`background-position`'s per cents of the room left), its
tiles (`background-repeat`, at most 400). **`text-indent`** (inherited, a length or a per cent)
moves a block's first line in, or out for a hanging indent. **`float: left | right`** lays the
element out apart at its width (`width`, else its content's, at most 0.85 of the room) and puts it
in a box of no height flush with that side, its items reaching down (pagination takes their reach
into account); the context keeps the floats beside the flow (their width, the height they still
go down), each box added takes its height (and space) off them, and the lines of a paragraph are
narrowed and moved past them line by line (a line as tall as its leading) until their bottom,
the boxes beside a float kept with it on its page. `clear` adds the space down to the bottom of the
floats of its side; an element that makes a block formatting context (`overflow`, flex, grid, a
table, columns, a drawing) is narrowed beside them and reaches below its own floats.
**`position: absolute`** takes the element out of the flow: it is laid out apart at its width
(`width`, the containing block's less `left` and `right`, or its content's), placed from its
containing block's padding box (the nearest `position: relative` or `absolute` element, whose frame
is then opened even without a ground; else the page's content box) by `left` / `right` and `top` /
`bottom` (from the bottom once the block's height is known), else where it would have been, and
kept on that frame (or on the next box, for the page). It is drawn where the frame starts: below 0
`z-index` just over the block's ground and under everything after it, from 0 over everything on
the page (or the merged list), by `z-index` then in the book's order, clipped by an `overflow:
hidden` block. **Columns** (`column-count` 1 - 6 and / or `column-width`, `column-gap` (normal:
1em), `column-rule`, `column-span: all`): the content is laid out apart a column wide and shared
out in bands: a band balanced (the least height that holds it in N columns, never after a box kept
with the next) when it fits a page, else a page tall; each band one box of the columns side by
side, a frame cut where a column ends, the rule in the middle of each gap between two columns that
hold something, an anchor or a heading of the columns a box of no height before the band; a child
of `column-span: all` ends the band before it and lies across the columns. A fixed `height` keeps
the last child's bottom margin inside it. R7: the frames of the columns are drawn under their
items. `@page :first`, `:left` and `:right` give a page its own
margins (a mirrored gutter), the text as wide as the narrowest of them; R7: with an `@page` rule the
built-in header, rule and footer only when the frontmatter asks, at the page's own margins and
never in one under 18 pt, and a box of nothing up to half a point over a page kept on it. Every
block's `#id` is an anchor (a box of nothing at its top; out of a merged row too, at its place);
`::: a href=` makes the frame a link on each page it is on; `[text](href){.a}` gives the link's
`a` element classes, and its `text-decoration` decides the underline. Inline content
takes its elements' styles (`strong`, `em`, `code`, `a`, `span.class`): font, size, colour,
weight, `letter-spacing`, `text-transform`, `white-space: nowrap`, and a box behind a span
(ground, gradient, corners, border, padding) along its runs. `display: flex` lays its items out
by `flex-basis` / `width` / their text, then grows or shrinks them, `justify-content` across and
`align-items` down (a column of a fixed height shares its free height); `display: grid` makes
rows of `grid-template-columns` tracks (lengths and `fr`), its items as tall as the row. Tables
are the built-in tables with CSS: `thead` / `tbody` / `tr` / `th` / `td` elements, each cell's
padding, borders, ground and `vertical-align`, the row's ground, widths from the cells' text,
`width`, `table-layout: fixed` or `widths=`. Lists draw `::marker` (its `content`, colour and
size, or the `list-style-type`); code blocks take `pre`'s font, size and leading and their
tokens' colours from `span.kw`, `.fn`, `.str`, `.cm`, `.num`, `.punct` rules. Nothing anywhere
tests a class name: `test_press` renames every class of a book and its sheet and compares the
PDFs byte for byte, and `pdf_audit.py` does it again with `examples/print-css.md`.

## Colour emoji

The system's colour emoji font (Segoe UI Emoji, Apple Color Emoji, Noto Color Emoji; or
`emoji_font:` / `--emoji-font`) is opened, and its colour tables checked, the first time an
emoji is met. A code point of default emoji presentation (U+1F300 - U+1FAFF and the
Emoji_Presentation list of U+231A - U+2B55), or any followed by U+FE0F, goes to it ahead of
every other font when it has a colour glyph for it; U+FE0E keeps the text presentation. Its
glyphs are measured as one cluster with the U+FE0F after them (a break allowed on both sides).
COLR version 1 (R6; Windows 11's Segoe UI Emoji): a glyph's paint graph in the BaseGlyphList is
walked (`apress_ttf_colr_paint`, inside the PDF boundary: 32 deep, 4,096 paints, 256 fills, every
read within the table, a PaintColrGlyph cycle refused) into fills, bottom first: a glyph's outline
(through the transforms in force: PaintTransform, Translate, Scale, Rotate and Skew, about a centre
or not, with sine and cosine of its own) clipping a colour (PaintSolid; a sweep as its stops' mean)
or a gradient (PaintLinearGradient, its third point brought square as OpenType says;
PaintRadialGradient) of up to 32 stops, offsets outside 0 - 1 moving its ends; PaintComposite
draws the backdrop then the source (DEST_OVER the other way, SRC or DEST alone, CLEAR nothing; a
source in a colour at that colour's alpha, in a glyph clipped by it too); the ClipBox bounds it.
A graph that does not hold together gives no fill and the glyph's version 0 layers are drawn. In
the PDF each version 1 glyph is one form XObject (a transparency group in font units, drawn once a
glyph and text colour, at the text's alpha through `cm`): solid fills as paths, gradients as
native axial and radial shadings in the outline's clip, their alphas through a soft mask (a
luminosity group of the same shading in gray) when they differ. In pixels the fills are drawn as a
picture of the glyph: each outline's coverage times its paint evaluated at every pixel. COLR
version 0 records with CPAL's first palette are drawn as layers of glyph outlines; fonts of pictures alone (CBDT / CBLC index formats 1 - 5 with PNG images 17 - 19,
sbix `png ` strikes, `dupe` followed once) as images, decoded once a glyph. In the PDF each
emoji is an `/ActualText` span; in pixels the layers are filled in their colours and the
pictures drawn as images.

## Themes

| | page | card | text | secondary | rule | accent |
| --- | --- | --- | --- | --- | --- | --- |
| `paper` | `#FAF8F4` | `#F1EDE5` | `#1A1A18` | `#5A564E` | `#DCD6CA` | `#A84C12` (green `#1F5E4B`, red `#A3321F`) |
| `print` | `#FFFFFF` (not painted) | `#F6F6F4` | `#141414` | `#555550` | `#DDDDD8` | `#A84C12` |
| `dark` | `#0F1113` | `#171A1E` | `#E9E6DF` | `#A9A49A` | `#2C3036` | `#D98245` |

## Drawing

`apress_render.c` walks a page's items (under-page decoration, the placed boxes, the
over-page header, footer and footnote rule) and hands them to one of three outputs:

- **PDF**: items stay rectangles, lines, Bézier paths, text runs and images; headings become
  the outline tree; `[links](#anchor)`, footnote marks and contents lines become annotations.
- **A sink** (`apress_render_sink`): the same page in pixels as fills, strokes, rectangles,
  images and clips; curves flattened to a quarter pixel, every glyph an outline (slanted for
  italic, stroked for bold, as in the PDF). The studio turns them into Acuens UI's display
  list (`aui_cmd_list`) and rasterizes them with `aui_raster`.
- **Pixels** (`apress_render_rgba`, `apress_render_png`): the engine's own sink, a scanline
  rasterizer accumulating signed areas per cell (non-zero winding), round joins and caps,
  bilinear images, in strips of 64 rows; `--selftest` of the studio compares both rasterizers.
  The canvas is the page's size times the scale rounded down (1.1; the studio's the same), every
  pixel inside the page: a full-bleed ground covers the last column and row whole.

**Clips in pixels** (R7). A clip with corners or of a path is more than a sink's rectangle. The
engine's rasterizer keeps a mask (a byte a pixel: the clip's coverage, even-odd or non-zero, times
the one before) that every paint passes through; for a sink of others the items a shaped clip
holds are kept and drawn apart through the engine's rasterizer into a picture of their own
(transparent at first, premultiplied, the clip its mask), handed to the sink's `image()` and kept
to the next drawing. **Shadows in pixels**: the colour at the profile's alpha for each pixel's
distance out of the plateau (from its corners' circles at the corners).

**Gradients in pixels.** A gradient (R3's two colours as R5's stops) is drawn as 128 bands
across its axis, each the shape's part within it (Sutherland-Hodgman, a little overlap against
seams) filled with the colour at its middle, t the projection on the axis as in the PDF's
shading: a step under 1 % of the colours' distance; R7: one with alphas of its own is a picture
instead, t and the stops at every pixel (the bands' overlap would show through it). Corners of their own are a path of four
arcs; a clip inside a clip is their intersection (a sink knows one rectangle). **Pictures of its
own** (R6): what a sink cannot draw (it fills in one colour) is made here as pixels and handed to
its `image()`: a radial gradient (the path's coverage, the two circles' t solved at every pixel,
the stops interpolated premultiplied), a COLR version 1 glyph (each fill's coverage times its
paint, composited premultiplied) and an image at an opacity; for the engine's own rasterizer they
are freed at once, for a sink of its own (the studio's) they stay in the document's arena, made
once for a scale and place. Dashes of lines and paths run on from one segment to the next; a turned text's
outlines turn about its origin.

## EPUB 3.3

`src/apress_epub.c` (1.1) writes the book a document already holds, parsed and laid out, as a
reflowable EPUB 3.3: the PDF and the EPUB come from one opening. Nothing of it reaches the PDF
boundary (`test/pdf_seam_test.c` links the same three files as before), and nothing in it reads a
book's class name: classes and ids are copied into the XHTML as they are.

**The container.** An OCF ZIP written here: the `mimetype` entry first, stored, no flags, no extra
field (its text at offset 38), then every entry deflated by `apress_zlib_compress` with its 2-byte
zlib head and Adler-32 trailer taken off (raw RFC 1951), or stored when that is not smaller
(pictures are stored at once); CRC-32 from `apress_crc32`, UTF-8 names (flag 0x0800), "made by"
and "needed" 2.0. With `--deterministic` every entry's time is 2026-01-01 00:00 and
`dcterms:modified` 2026-01-01T00:00:00Z (`SOURCE_DATE_EPOCH` gives its own); a civil date comes
from the seconds without the C library (`apress_civil`, which the PDF's dates use too). The
entries are sorted into a fixed order before the archive is written: the mimetype,
`META-INF/container.xml`, `OEBPS/content.opf`, `nav.xhtml`, `toc.ncx`, the sheets, the
chapters, the pictures, the fonts.

**Chapters.** The top-level blocks are cut into chapters at a level-1 heading, a `::: section`,
a `::: banner` and a page break, never leaving an empty chapter (a `::: style`, a page break and
an empty container show nothing). The cover block is the cover picture, not text.

**Two passes.** Every chapter is written twice into one buffer. The first pass gives every
anchor (a heading's id, a block's `#id`, a link's `{#id}`, `fig-N`, `eq-N`, `fn-N`, `fnref-N`) an
XML id unique in its document, an NCName whose first character is a Latin letter or `_` (`id-`
before anything else, and before `ap-`, the writer's own), `-2`, `-3` after one already given;
a character a name cannot hold, CJK and fullwidth punctuation (U+3001 - U+303F, U+FF00 - U+FFEF)
too, is a `-`, never two together nor one at the end (`# 为什么？` is `id-为什么`);
the first of each id the book writes is entered with its chapter in a hash table. The second pass
writes the documents, each `#id` link to `#x` or `chNNN.xhtml#x`, or, when it reaches nothing, a
`span` with the link's classes. Ids come out the same in both passes because the passes walk the
same tree in the same order (drawings, skipped by the first, give out ids of their own prefix
only). Footnotes go at the end of the chapter that first refers to them, as `epub:type`
`noteref` / `footnote` with a link back; a reference inside a link is a plain number.

**Elements.** Blocks keep the tags the print CSS layer gives them (`p`, `h1`-`h4`, `ul` / `ol` /
`li`, `blockquote`, `pre`, `table` / `thead` / `tbody` / `th` / `td`, `figure` and `figcaption`,
`aside` for callouts, `header` for banners, `section`, `div`, `a`, `nav`), so the book's sheet
selects the same elements in both outputs. Inline runs are flat in the parser: the writer opens
and closes `a`, `strong`, `em`, `del`, `mark` and spans (classes, a colour, a capsule) as the
style of each run changes. `::: a href=` is itself the link and nothing inside it another (inner
links become spans); any other container's `href=` wraps its content in one `a`. Built-in
containers carry `ap-*` classes (`ap-callout ap-note`, `ap-card`, `ap-banner`, `ap-columns`,
`ap-goal`, `ap-code`, ...) for `book.css`.

**Drawings.** Charts and TeX are drawn from the same display list as the PDF
(`apress_chart`, `apress_math`) as inline SVG: rectangles, lines, paths and text, each text run
given its PDF width (`textLength`) so that another font keeps the layout. Inline formulas are
sized in ems of the text and drawn in `currentColor` (a reserved ink marks them), display ones
centred with their number. A book's `::: svg` is passed as its source, cleaned in one pass into
well-formed XML: the writer's root (`xmlns`, `viewBox` from the block's argument or the source's
own `<svg>`, the theme's ink as `fill`), SVG's spelling of names restored (`viewbox`, `refx`,
`lineargradient` ...), every element closed, a name given twice (in any case) once, ids and the
references to them renamed `ap-sN-...`, `script`, `foreignObject`, `image`, event attributes and
references outside the drawing removed, stray `&` escaped, `&nbsp;` a character reference, the
theme's colour names as hex, a colour of `var()` moved into `style` where CSS reads it.

**Style sheets.** `book.css` is written from the theme and the design tokens; with style sheets
of the book's own it holds only the built-in containers and drawings, the rest being the book's
(as in its PDF). Grounds are translucent or carry their own ink, so night modes stay readable.
`author.css` is the book's sheets as `apress_css.c` read them (comments out), statement by
statement: `@media print` and `all` unwrapped and screen-only rules left out (what the PDF reads),
`@media` of a feature query (a `(` in its prelude: `(prefers-color-scheme: dark)`, `screen and
(max-width: ...)`) kept with its rules made safe the same way, but for print alone (unwrapped),
`@page`, `@font-face`, `@import` and other at-rules left out, each `url()` a picture loaded as the
PDF loads it and bundled as `../images/imgNNN`, or `none`. Print sheets paint light grounds and
dark inks that a reader's night mode cannot reach, so the sheets of a light theme without a
`prefers-color-scheme` of their own end with one night: the page inverted (`invert(.91)`) with its
hues turned back (`hue-rotate(180deg)`) and pictures inverted again, no class named. The cover's
document links `book.css` alone, its picture untouched by the book's margins or that filter.

**Fonts.** With `embed_fonts`, the body font gets a subset of every code point the manuscript
writes (with printable ASCII, the labels and the sheets' text: `content: "..."`), the monospace
font one of its code, or of the body's set when an `@font-face` of the sheets is its file too (a
label or a drawing's text in that family outside the code: one subset, nothing missing), the
sheets' `@font-face` faces the body's set under their own family names, weights and styles; one file per
font program (`fonts/fN.ttf`, with a cmap), `fonts.css` declaring them. A font whose licence
forbids embedding (fsType 2) is left out with a message.

**Pictures and the cover.** A book's PNG is written again from its decoded pixels (no chunk of the
file's own, alpha only when used), a JPEG as it is. The cover is `cover_image:` (PNG or JPEG),
else the first block when it is a `::: cover` on page 0, or, in a book with style sheets, a
container alone on a full-bleed first page (a named page with no margin, the next page another):
page 0 drawn at 144 dpi by the engine's own rasterizer. A book without one has no cover.

**Checks.** `apress_epub_check` (the self-test, the tests and the fuzzers) reads a container back:
the end of central directory, every entry's local header, the mimetype at 38, every entry inflated
to its size and its CRC-32, clean names, and every `.xml`, `.opf`, `.ncx` and `.xhtml` through a
small XML 1.0 well-formedness reader. `test/epub_audit.py` goes further with Python's own parser:
the manifest whole, every link and fragment, ids, the spine, the NCX, the sheets, the fonts'
checksums, no host path.

## The studio

A title bar of its own (the book, its pages and the time of the last layout, zoom, one or two
pages a row, the theme, Export PDF, the window's buttons), the contents on the left (a click
scrolls to the chapter), the pages in the middle with soft shadows. Pages are rasterized at
the screen's resolution and kept until the zoom, the theme or the book changes. The book's
file time is checked twice a second and nothing else runs while idle; a save lays the book
out again at the page on screen. Keys: PgUp / PgDn / Space, Home / End, Ctrl+E export,
Ctrl+0 fit the width, Ctrl+= / Ctrl+- or Ctrl+wheel zoom, T theme, B contents, D one or two
pages. A `.md` dropped on the window is opened.

## Scale

Every stage is linear in the size of the book. The parser finds headings' slugs and footnotes
in FNV-1a indexes (open addressing, at most half full); pagination keeps one buffer for its
footnote counts; decoration draws, per page, only the frames its boxes are in (in the book's
order); anchors live in the same kind of index, so contents lines, links and their checks are one
lookup each; the PDF writer finds an outline item's previous sibling in one step and each page's
links with a cursor. `test_press` writes a thousand pages (a card frame, an anchored heading,
links and a footnote each) for `pdf_audit.py`, then checks that sixteen thousand pages take about
four times as long as four thousand; it also lays out a hundred thousand pages to check the
contents' six-digit page numbers.

## Limits and robustness

The parser never fails on malformed input: an unclosed fence, container, formula or marker
becomes text and a lint message with its line number; containers nest 32 deep and inlines 16
deep before the rest is read as text (said once); a table keeps up to 256 columns, a row with
more cells than its header widens the table, and every message is said once however often the
layout measures the same thing. A book is at most 256 MB (a larger one is refused with
"the book is larger than 256 MB", a missing one with "cannot read"); a PDF at most a million pages, links, bookmarks and gradients each (and 9 999 999 999 bytes); images at most 16 megapixels;
fonts are checked offset by offset and a malformed one is refused (`--font`) or skipped
(system fonts). A style sheet is at most 4 MiB. `./build.sh test` runs thousands of mutated
books (bytes flipped, cut, deleted, duplicated, tokens injected; SVG groups, markers and
gradients among them), half as many mutated style sheets and a tenth as many mutated COLR / CPAL
fonts through the parser, the layout, the PDF writer and the rasterizer, and on Linux the whole suite again under AddressSanitizer and
UndefinedBehaviorSanitizer (with `float-cast-overflow`).

## Gates

`./build.sh audit` checks: the CLI at most 415 000 bytes (435 000 with Clang) and the studio
at most 535 000 (565 000 with Clang; 1.1's gates); the
libraries each program links (the CLI: KERNEL32 and the UCRT, `libc.so.6` with glibc 2.34 or
older symbol versions, libSystem); ASLR, DEP, PIE, RELRO, BIND_NOW, a non-executable stack
and the stack protector where they apply; the library's symbols (`apress_` only, no `main`);
the PDF boundary's includes and names; no `<math.h>`, no libm call, no `_GNU_SOURCE`, no
third-party header; `deps.lock` and the files in use; the workflows; personal data in files
and history. `test/pdf_audit.py` reads every PDF the tests make with nothing but the Python
standard library: the cross-reference offsets, every Flate stream, the font programs and their
table checksums, the text recovered through ToUnicode, the outlines and the links; and
`test/epub_audit.py` every EPUB they make (the container, every XML document, the manifest, the
links and fragments, the ids, the fonts, no host path). `./build.sh bench` also times the EPUB of
the hundred pages (at most 25 ms).

On Windows the programs are linked with link-time optimization: MinGW ld keeps every
function's unwind table (`KEEP(*(.pdata*))`), so `--gc-sections` alone removes nothing, while
LTO drops unused code before it is generated. Since R5 the programs carry no unwind tables on
Windows either (`.pdata` / `.xdata`; on Linux no `.eh_frame`): C without exceptions, handlers,
`setjmp` or threads, stripped; a fault ends the process with or without them, and only a
debugger's or a crash dump's stack walk through the engine is lost (10 KB less). GCC links in
one partition with interprocedural points-to analysis (`-fipa-pta`); Clang links with lld, the
runtime's few unwind entries, its `.eh_frame` stub and its TLS template merged into `.rdata`
(every section is padded to 512 bytes), and calls `memset` rather than unrolling it. On Linux GCC links the
engine with the same link-time optimization (one partition, `-fipa-pta`), acuens/ui compiled
first as plain objects with the same warnings and hardening: across the whole program GCC 14
takes its X11 cursor's hot spot for unset (`-Wmaybe-uninitialized`), and a pinned dependency is
neither changed nor silenced. Clang on Linux links as before (its LTO needs a linker plugin).
