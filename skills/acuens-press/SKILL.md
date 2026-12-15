---
name: acuens-press
description: Write and publish Chinese, English or bilingual books, reports and handbooks as true vector PDF and reflowable EPUB 3.3 with acuens/press (Markdown+ to PDF 1.7 and EPUB 3.3 in pure C99). Use it to draft a manuscript with a design system in its frontmatter or a standard print style sheet (CSS), covers, chapter banners, cards, dark code cards, SVG figures bound to the sheet, colour emoji and a styled table of contents; to tune type size, leading, margins and density; and to check the result (deterministic builds, pdf_audit.py, epub_audit.py, rendered pages).
---

# Publishing with acuens/press

A book is one Markdown+ file: a frontmatter of design tokens (or a print style sheet), then the
text. The engine sets it (CJK line breaking, justified text, keep rules, footnotes, contents,
bookmarks) and writes a PDF whose text stays text. Build `./build.sh build` once (see
`AGENTS.md`), then:

```sh
acuens-press build book.md -o book.pdf --deterministic --json   # pages, fonts, contents, warnings
acuens-press build book.md -o book.epub --deterministic --json  # the same book as EPUB 3.3 (chapters, pictures, drawings)
acuens-press render book.md -o pages --dpi 110 --pages 1-4      # PNG pages to look at
acuens-press inspect book.md --json                             # without writing anything
```

`examples/print-css.md` (with `print-css.css`) is a book styled by CSS; `examples/editorial.md`
uses every R4 feature below; `examples/design.md` the R3 design system; `examples/showcase.md`
the plain book (formulas, charts, tables, footnotes).

## Frontmatter: the tokens

| Key | Values | Effect |
|---|---|---|
| `title` `subtitle` `author` `date` `lang` | text; `lang: zh` or `en` | metadata, labels (目录 / Contents, 图 / Figure) |
| `page` | `A4` `A5` `Letter` `16:9` `210 x 297 mm` | the page |
| `margin` | `20mm` / `19mm 17mm` / `19mm 17mm 18.5mm 17mm` | one length (top and bottom x1.08); two, three or four as in CSS (top right bottom left), exact; each side at most a third of the page's width (left, right) or a quarter of its height (top, bottom): beyond that it is clamped, with a warning |
| `font_size` | `10pt`, `10.3`, 7 - 28 | the body size (A4 default 10.5 pt) |
| `line_height` | `1.72`, 1.1 - 2.6 | the body leading (default 1.78) |
| `density` | `default`, `compact` | `compact`: the publishing scale for paragraphs, lists, headings, banners, callouts, cards, tables, code, figures, columns, contents |
| `font_synthesis` | `stroke` (default), `none` | `none`: no synthetic bold anywhere (PDF and pixels); bold set apart by a deeper ink |
| `theme` | `paper` `print` `dark` | the base palette |
| `primary` `accent` `page_bg` `card_bg` `ink` `ink2` `line` | `#rrggbb` (quote it) | the palette over the theme |
| `code_theme` | `dark` | code blocks dark even in a light book (inline code keeps the page's own chips) |
| `heading_style` | `bar` | an accent bar before each H2 |
| `table_style` | `solid` | the head in `primary`, a grid, striped rows |
| `figure_frame` | `true` | figures in a framed card, a dashed rule over the caption |
| `toc` `toc_depth` `toc_style` `toc_subtitle` | `true`; `1`-`3`; `pill` / `tag`; text | contents after the cover; their depth; labels for "第 1 章" (`tag`: 4 pt corners, a fine border, tight lines); a subtitle |
| `strong_mark` | `true` or `"#0F766E"` | bold underlaid in the accent (or that colour) at 13 %, in paragraphs, list items, cards and callouts |
| `header` `footer` | `"{title}\|{chapter}"`, `"{title}\|\|{chapter}"`, `none` | running lines: `{title} {subtitle} {author} {date} {chapter} {page} {pages}` |
| `number_headings` `equation_numbers` | `true` | 1.2.3 headings; (1) formulas |
| `font` `mono` `emoji_font` | a `.ttf` / `.ttc` path | the fonts (else LXGW WenKai GB Screen, then the system's; the system's colour emoji font for emoji) |
| `style` | `styles.css` (several: `a.css, b.css`) | print style sheets, relative to the book (see "A print style sheet") |
| `identifier` `publisher` `rights` `description` | text (`urn:isbn:978...`, a UUID URN) | the EPUB's metadata (`--identifier`, `--publisher` win); without an identifier a stable `urn:acuens:press:...` of the book |
| `cover_image` | a `.png` / `.jpg` path | the EPUB's cover picture, before a `::: cover` drawn as one |

A value the engine does not know gives a warning (in `--json`) and the default: read the
warnings after every build.

## A print style sheet (CSS)

Give a sheet with `style: styles.css`, `--style styles.css` (repeatable) or inline:

````markdown
::: style
:root { --brand: #0F766E; }
.my-box { border-left: 4px solid var(--brand); border-radius: 0 8px 8px 0; padding: 3mm 4mm; }
@page { margin: 20mm 18mm; @bottom-center { content: "— " counter(page) " / " counter(pages) " —"; } }
@page ch01 { @top-right { content: "第 1 章 · 期权的本质"; } }
.ch01 { page: ch01; break-before: page; }
:::
````

Every block is an element with its HTML tag (`h1`-`h4`, `p`, `ul`/`ol`/`li`, `blockquote`,
`pre`, `table`/`thead`/`tbody`/`tr`/`th`/`td`, `figure`/`figcaption`, `svg`, `hr`; inline
`strong`, `em`, `code`, `a`, `span`). Classes and ids:

- `::: div .card .accent`, `::: section #ch1 .ch01`, `::: .note-box` (a div), and any built-in
  container: `::: card .platform`; a container with classes is a CSS box, one without keeps its
  built-in look.
- `{.data widths=18,22,30,30}` on the line before a table, a list, a quote, a paragraph or a fenced
  code block, or `::: table .data-table` round a table (no box of its own: `table.data-table`
  rules match); headings `## Title {#id .cls .notoc}`.
- An `#id` may start with any letter or `_` (`#ch1`, `#front`, `#appendix`); three, six or
  eight hex digits stay a colour. Every block's id is an anchor: `[see](#ch1)` jumps to it.
- `::: a .toc-link href=#ch1` (or `href=https://...`, on any container) makes the whole block a
  link: a contents row of `[1]{.num} [Title]{.name} [6]{.pg}` with `a.toc-link { display: flex;
  text-decoration: none; }`. `[text](#ch1){.back}` gives the link's own `a` element a class.
- Inline `[text]{.tag .call}` is a `span` of those classes; `[text]{#B91C1C}` (or
  `{color=#B91C1C}`) only colours it. `[text]{pill @teal}` is still the built-in capsule; in a
  book with a sheet, `{.pill}` and `{.badge}` are classes like any other.
- Code tokens are `span`s of `pre` with the classes `kw`, `fn`, `str`, `cm`, `num`, `punct`:
  `.code-card .kw { color: #7DD3FC; }` colours them.

The engine reads standard CSS only and knows no class name: renaming every class in the book and
the sheet gives the same PDF to the byte. Supported: `@media print` / `all` (`screen` skipped),
`@font-face` (`src: url("a.ttf"), url(b.ttf), url('file:///C:/Fonts/a%20b.ttf') format("truetype")` beside
the sheet, `local()` / web / `data:` passed over; `font-weight: 400`, `bold`, `600`, a range `100 900`;
`font-style: italic`; a family's bold and italic files picked for `strong`, `em` and headings and never
stroked or slanted again; `font-family: 'Latin', 'CJK', sans-serif` takes the second face for what the
first lacks), `@page` with `:first` / `:left` / `:right`, named
pages and the six margin boxes (`content`, `counter(page)`, `counter(pages)`, font, colour,
borders, padding, `vertical-align`); the four combinators, `:root`, `:first-child`,
`:last-child`, `:only-child`, `:nth-child(An+B)`, `:nth-last-child()`, `:not()`, `::marker`,
`::before`, `::after`; `!important`, `inherit` / `initial` / `unset`, `var(--x, fallback)`,
`calc()`; colours (`#rgb[a]`, `#rrggbb[aa]`, `rgb()`, `rgba()`, `hsl()`, `hsla()`, the slash form
`rgb(15 118 110 / 20%)` / `hsl(174 78% 26% / 0.2)`, hues in `deg` / `turn` / `rad`, names,
`transparent`, `currentColor`); `linear-gradient()` of 2 - 8 stops at any angle or to a side or
corner (a hard stop to `transparent` paints the band with its alpha) and `radial-gradient()`
(`circle` / `ellipse`, `closest-side` ... `farthest-corner` or radii, `at 30% 30%`), both native
PDF shadings; `background-image: url("paper.png")` (beside the sheet; PNG or JPEG up to 32 MiB)
with `background-size: cover | contain | W H`, `background-position`, `background-repeat`;
`box-shadow: 0 8pt 20pt rgba(15,23,42,.25)` (up to four, `inset` too; smooth native shadings);
`opacity` (the element and all it holds); `text-indent: 2em` (or `-1.5em` with a padding for a
hanging indent); corners of their own (`border-radius: 50%` a circle or pill) and borders: the
twelve `border-top-width` ... `border-left-color` over `border:`, sides of other colours mitered
round the corners; negative margins (a banner pulled into its box's padding:
`margin: -12pt -12pt 8pt`);
`display: block | inline-block | flex | grid | none` (a table stays a table); flex (`row` / `column`, `wrap`,
`justify-content`, `align-items`, `flex: 1`, `gap`) and grid (`grid-template-columns: repeat(2,
1fr)`, rows of equal height); `overflow: hidden` (everything inside clipped to the padding box's
round corners: cells, banners, pictures, across pages); `position:
relative` with `top` / `left` / `right` / `bottom`; `position: absolute` on a block (`::: div
.stamp`, not an inline span) placed in its nearest positioned ancestor's padding box (else the
page's content box), `z-index` below 0 under the text, from 0 over everything; `float: left |
right` on a block (`width`, else its content's) with the lines beside it, `clear: both`; columns
(`column-count: 2; column-gap: 6mm; column-rule: 0.5pt solid #CBD5E1`, `column-span: all` on a
child heading), balanced, a page of columns at a time when longer; tables (`thead`, stripes by `:nth-child`,
`table-layout: fixed`, `vertical-align`); `break-before` / `break-after` / `break-inside` and
`page-break-*`; `letter-spacing`, `text-transform`, `white-space: nowrap`.

## Components

**A full-bleed cover.** `bg:` (one colour or `#a #b`, a native gradient) turns `::: cover` into a
page of its own. Long `footer_sub` wraps beside `footer_right` / `footer_right2`, never under them.

```markdown
::: cover
bg: #0D1B2A #0F2E3A
top_left: ACUENS · 精排出版系列
badge: R4 精排版
kicker: EDITORIAL PRECISION
kicker_spacing: 1.2
title: 个人极简软件工厂
subtitle: 用**更深的墨色**标出重点。
highlight_color: #5EEAD4
pills: **字体** · 不合成粗体 | **密度** · 出版级紧凑
pill_radius: 6
footer_left: Acuens Press
footer_sub: 七个主题：设计令牌、原生渐变、全出血封面……
footer_right: 2026 · 精排初版
footer_right2: v1.0.0
::: svg viewbox=400 120
<svg viewBox="0 0 400 120">…</svg>
:::
:::
```

**A chapter banner.** Its `#` title is a real H1 (contents, bookmarks); `header=` gives the
running header a short form of it; `toc_tag=` and `toc_title=` give its entry in the contents
("第 1 章 · 四层零月租", the tag a capsule with `toc_style: pill` or `tag`), apart from the
header; `::: goal` inside it is set in amber on glass.

```markdown
::: banner bg=#162436,#1E3A52 kicker="CHAPTER 01" kicker_color=#5EEAD4 header="第 1 章 · 四层零月租" toc_tag="第 1 章" toc_title="四层零月租"
# 第 1 章 · 四层零月租个人软件工厂：从一台旧笔记本开始 {#ch01}

导语一两行。

::: goal
**本章你将掌握：**四层架构 · 零月租清单
:::
:::
```

**A dark code card.** The code sits on the card itself: one surface, no frame of its own, in
line with the title; the title bar's `badge=` is teal, and the code shows no second badge.

````markdown
::: card dark=true badge="BASH / SHELL" 一键部署脚本
```bash
./build.sh build && ./build.sh test
```
:::
````

**Cards side by side.** `::: columns` of `::: col` (a weight after it: `::: col 2`), each a card
with a coloured head: `::: card head=#0F766E,#0D9488 badge=本地 采集与加工`. Cards in a row are as
tall as the tallest (`::: columns align=top` keeps their own heights). More than 6 columns wrap
onto further rows of 6, with a warning. Other card keys: `bar=` (left bar), `top=` (top bar),
`bg=` (ground or gradient), `border=`, `align=center`.

**Figures.** `::: figure 图 1-1 个人极简软件工厂四层架构` keeps the number written ("图 1-1",
"Figure 2.3", "Fig. 4") in the accent and adds none; `::: figure 架构图` is numbered for you.
Inside: `::: svg viewbox=W H` (see "SVG" below), or `::: chart`, or an image `![alt](file.png)`.
With a style sheet, `figcaption` rules colour and size the caption.

**SVG.** The subset: `<svg>`, `<g>` and `<a>` (nested 16 deep, each passing on `fill`, `stroke`,
`stroke-width`, `stroke-dasharray`, `stroke-linecap`, `stroke-linejoin`, `opacity`,
`fill-opacity`, `stroke-opacity`, `font-family`, `font-size`, `font-weight`, `text-anchor`,
`color` and its `transform`: `translate`, `scale`, `rotate(a [cx cy])`, `matrix`, chained;
`skewX` / `skewY` are said and left out), `<path>` (all commands, arcs included), `<rect>` (`rx`),
`<circle>`, `<ellipse>`, `<line>`, `<polyline>`, `<polygon>`, `<text>` (turned with its
transform; runs of white space one space unless `xml:space="preserve"`; XML entities); `<defs>`
with `<marker>` (`viewBox`, `refX` / `refY`, `markerWidth` / `markerHeight`, `markerUnits`,
`orient="auto"`, `"auto-start-reverse"` or an angle; its own shapes drawn at `marker-start` and
`marker-end`) and `<linearGradient>` (`x1`-`y2`, `gradientUnits`, up to 8 `<stop>`s with
`stop-color` / `stop-opacity`): `fill="url(#g)"` is a native PDF shading. The view box clips;
at most 4,000 elements and 100,000 path points. With a style sheet, a drawing takes
`var(--x)` (in attributes, `style=""` and stops), its element's `color` as `currentColor`,
and the sheet's `.class` rules for `fill`, `stroke`, `stroke-width`, `opacity`, `font-*`:

```markdown
::: div .diagram
::: svg viewbox=200 60
<rect class="node" x="10" y="10" width="80" height="40" rx="6"/>
<rect x="110" y="10" width="80" height="40" rx="6" fill="var(--accent, #C2410C)" stroke="currentColor"/>
:::
:::
```

with `.diagram { --brand: #0F766E; color: #334155; } .node { fill: var(--brand); stroke: currentColor; }`.

**Colour emoji.** 🧭 💡 📊 ⚠️ ✍️ come from the system's colour emoji font (Segoe UI Emoji on
Windows; Apple Color Emoji, Noto Color Emoji elsewhere; or `emoji_font:` / `--emoji-font`) ahead
of every other font: COLR layers as vector glyphs in their colours, CBDT / sbix pictures as
images, each copied back from the PDF as the very characters. `U+FE0E` after one asks for the
text presentation.

**Callouts.** `::: note`, `tip`, `important`, `warning`, `caution`, a title after it; `icon=none`
when the title carries its own symbol; `bg=` and `bar=` recolour it.

**Contents.** `::: toc 点击任意章节标题可直接跳转` puts them where it stands, the subtitle under
a rule; `toc_style: tag` labels "前言", "第 1 章", "附录". A heading that must not be listed:
`## AI 时代正在发生的「信任反转」 {.notoc}` (also `{notoc}`, `{#id .notoc}`). A heading of any
length stays whole in the contents and the bookmarks (beyond 4,096 bytes it is cut, with a
warning).

**Capsules.** `==@teal:Call==` (teal red amber blue navy green gray purple, or `==#B91C1C:Put==`);
`[B 轨 · 已上线]{pill}` (the accent; `{pill @amber}`, `{pill #7C3AED}`) and `[草稿]{badge}`
(slate). A capsule stays on one line whenever the column is wide enough for it (it wraps only in
a column narrower than itself), and a table column is made wide enough for it.

## Recipes

- **A ticket, a pass, a poster (a page of its own)**: an `@page` rule makes the page the sheet's:
  the book's built-in header, rule and footer appear only when the frontmatter asks
  (`footer: "{page} / {pages}"`), and never in a margin under 18 pt. A full-bleed page is
  `@page { size: A4; margin: 0; }` with a block of `min-height: 297mm; box-sizing: border-box`;
  a boarding pass is a rounded grid that clips its cells:

  ```css
  @page { size: 210mm 99mm; margin: 6mm; }
  .pass { display: grid; grid-template-columns: 2fr 1fr; border: 1pt solid #0F172A;
          border-radius: 10pt; overflow: hidden; box-shadow: 0 8pt 20pt rgba(15,23,42,.25); }
  .stub-top { background: #0369A1; margin: -10pt -12pt 8pt -12pt; padding: 6pt 12pt; }
  ```

- **An Amazon KDP paperback or hardcover (6 x 9 in)**: one sheet sets the trim size, a mirrored
  gutter on the binding side and a full-bleed cover:

  ```css
  @page { size: 6in 9in; margin: 0.75in 0.5in 0.75in 0.5in;
          @bottom-center { content: counter(page); font-size: 9pt; } }
  @page :right { margin-left: 0.875in; margin-right: 0.5in; }   /* odd pages: the gutter on the left */
  @page :left  { margin-left: 0.5in;   margin-right: 0.875in; } /* even pages: on the right */
  @page cover { margin: 0; @bottom-center { content: none; } }
  .cover { page: cover; height: 9in; box-sizing: border-box; padding: 1in 0.75in;
           background: #0D1B2A url("cover.jpg") center / cover no-repeat; color: #FFFFFF; }
  p { text-indent: 2em; margin: 0; }
  ```

  The text is as wide as the narrower of `:left` and `:right` (here 4.625 in), so it never runs
  into the gutter; page 1 is a right-hand page. KDP's minimum inside margin grows with the page
  count (0.375 in to 150 pages, 0.5 in to 300, 0.625 in to 500, 0.75 in to 700, 0.875 in
  beyond): set `margin-left` of `:right` (and `margin-right` of `:left`) to it. For a
  hardcover's wrap (front, spine, back on one sheet), lay the wrap out as one `@page wrap`
  page of its full size with `::: div .wrap` and three `display: flex` columns; embed every
  font (`--font`, `--mono`, `--emoji-font`, `--no-system-fonts`) and check the PDF with
  `pdf_audit.py`.

- **A single-weight Chinese font** (LXGW WenKai, most 楷体 and 宋体 downloads): write
  `font_synthesis: none`. Synthetic bold strokes the outlines and blurs them; without it the PDF
  has no `2 Tr` at all and bold is a deeper ink (white on dark grounds), best with
  `strong_mark`.
- **A long book**: `density: compact`, then `font_size: 10pt`, `line_height: 1.72` and four
  margins (`19mm 17mm 18.5mm 17mm`). The chapter of `examples/editorial.md` ten times over
  takes 15 pages so, 16 with `density: compact` alone, 17 with neither; frames that must stay
  whole (cards, code, banners) decide how much more a given book saves.
- **A chapter title too long for the header**: `header: "{title}||{chapter}"` gives the chapter
  the room the title leaves; a banner's `header="..."` shortens it.
- **Front and back matter in the contents only at the top**: `{.notoc}` on their subsections.
- **A book that should look like its HTML**: keep its sheet as it is (`style: styles.css`) and
  give the blocks the sheet's classes (`::: div .chapter-header`, `{.data-table}`); a named
  `@page` per chapter (`page: ch01`) gives each its running header.
- **SVG**: always a `viewBox`; keep text inside it (the engine does not wrap SVG text).
- **Wide content**: a table too wide for the page is set in parts (each as many columns as fit,
  with a warning); a row taller than a page is cut between lines, its header repeated; a
  formula too wide is scaled down (to half its size), then set as wrapped text with a warning.
- **Big books**: a manuscript is at most 256 MB (split larger ones). Short-text throughput is
  linear (a million short pages, a page tree of 64 kids a node); rich layout is the measure to
  plan with: 101 pages of text, tables, formulas, charts and code in about 45 ms (gate 70 ms,
  16 MiB).

## Messages

Every problem is a warning in `--json` (`warnings`), said once, never a crash:

- the frontmatter: an unknown key; a value not in its list (`code_theme`, `heading_style`,
  `table_style`, `figure_frame`, `toc_style`, `toc_depth`, `strong_mark`, `density`,
  `font_synthesis`); a switch that is not a boolean (`true yes on 1` / `false no off 0`); a
  length with a wrong unit (`11foo`, for `margin`, `font_size`, `line_height`); margins clamped;
- the structure: containers nested deeper than 32 (read as text); an unclosed fence, container
  or formula; a table row with more cells than its header (kept, the table widened) or more
  than 256 (kept in the last); more than 6 columns in a row (wrapped); a table too wide (set in
  parts); a cell's line taller than a page (cut); a formula wider than its column (wrapped);
- fonts and links: a glyph no font has; a font that cannot be used; a link to nowhere; a
  picture that cannot be read;
- SVG: a tag not closed, more than 4,000 elements, groups deeper than 16, `url(#id)` naming no
  gradient or marker, an unsupported transform, an unknown colour, a path that ends early;
- CSS: an unsupported property, selector or at-rule, a declaration without its colon, a rule
  without its braces, a sheet that cannot be read or is over 4 MiB; a `background-image` that
  cannot be read, is not PNG or JPEG, is over 32 MiB, or is not a local file (`http`, `data:`).

## The EPUB of a book

`-o book.epub` (or `--format epub`) writes the same book as EPUB 3.3 for Kindle, Apple Books,
Kobo, Google Play Books, WeChat Read and Calibre. What to know when writing for both:

- Chapters start at each top-level `#` heading, `::: section`, `::: banner` and `\pagebreak`:
  give each chapter its `#` (or a section) and the EPUB's contents follow the PDF's.
- Link with `[text](#id)`: every anchor (headings, `{#id}`, `::: div #id`, `fig-1`, footnotes)
  is found in whatever chapter it lands in. A link to nothing becomes plain text, silently in the
  EPUB: read the PDF build's warnings ("a link to nowhere").
- Covers: a `::: cover` first (drawn as the cover picture), or `cover_image: cover.jpg` (1600 x
  2560 px suits KDP); `--no-cover` leaves it out. A style sheet's full-bleed first page (a page
  of its own name, `margin: 0`) is drawn as the cover too.
- Readers bring their own fonts unless `--embed-fonts` (subsets of what the book writes; check
  the fonts' licences). Charts and formulas are SVG, sized to the text.
- A print style sheet comes along as `author.css` (no `@page` or `@font-face`: those are the
  paper's); `position`, `float` and columns are the reader's to honour, so keep the meaning in
  the text, not in the layout. Its `@media (prefers-color-scheme: dark)` and other feature
  queries are kept; a light book's sheet without one gets a night mode of its own (the page
  inverted, hues and pictures kept): write your own `@media (prefers-color-scheme: dark)` to
  choose the night colours yourself.
- Check it: `python3 -I test/epub_audit.py --epub book.epub` (the container, every XML document,
  the manifest, every link and fragment, ids, fonts, no host path).

## Checking a book

1. `acuens-press build book.md -o book.pdf --deterministic --json`: exit 0, and read
   `warnings`.
2. Build twice: the same bytes (`sha256sum`). The contract: on one machine with the same fonts,
   every build (GCC or Clang) writes the same bytes; on another machine, only with the same font
   files named (`--font`, `--mono`, `--emoji-font`) and `--no-system-fonts` as well as
   `--deterministic`.
3. `python3 -I test/pdf_audit.py --pdf book.pdf`: the structure, xref, `%%EOF`, page tree,
   fonts, the text read back, outlines and links, shadings, and the count of `2 Tr`; for the
   EPUB `python3 -I test/epub_audit.py --epub book.epub`.
4. `acuens-press render book.md -o pages --dpi 110 --pages 1-3` and look: the cover's footer,
   the contents' page (its header says 目录 / Contents), a banner, a table with capsules.
