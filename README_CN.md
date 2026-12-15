# Acuens / press

[English](README.md)

纯 C99 从零自研的矢量出版引擎：用纯文本写书，直出真矢量 PDF 1.7，以及（1.1 起）可重排的 EPUB 3.3。零浏览器、零 TeX、零 FreeType、零 HarfBuzz、零 zlib、零 libpng、零 PDF / ZIP / XML 库、零 C++，连 libm 都不用。人和 AI 智能体都能写的 Markdown+ 书稿，毫秒级排成带封面、目录、标题编号、卡片与提示框、分栏、跨页重复表头的长表格、代码、TeX 公式、图表和矢量图解的整本书。书稿也可以带一份标准的打印样式表：浏览器怎样打印，这里就怎样排，任何类名对引擎都没有特殊含义。

三样东西共用一颗引擎：

- **`acuens-press`**，无头出版命令（不超过 415 KB；Clang 构建不超过 435 KB）：`build` 生成 PDF 或 EPUB，`render` 输出 PNG 页面，`inspect` 检视书稿，全部支持给工具和智能体用的 JSON 报告。
- **`acuens-press-studio`**，原生 60 FPS 分屏预览台（不超过 535 KB；Clang 构建不超过 565 KB），由 `deps.lock` 锁定的 [Acuens UI 1.0.0](https://github.com/acuens/ui) 绘制：左侧目录、中间页面，书稿一保存就原地重排。
- **`libacuens_press.a`**，以静态库形式提供的引擎（`include/acuens_press.h`），以及可以单独使用的 PDF 写入内核（`include/apress_pdf.h`），后者不依赖任何其他模块。

## 页面由什么构成

- **文字始终是文字**：每个字形都取自字体本身。TrueType 与 TrueType 集合在本项目内解析，按书中实际用到的字形子集化（含复合字形及其部件，重算表校验和），以 CIDFontType2 + Identity-H + ToUnicode 映射嵌入，因此中英文都能选中、搜索、原样复制出来。样书里一个 26 MB 的中文字体只占约 130 KB。
- **其余全是路径**：分数线、根号、伸缩括号、大型算符、图表的折线、柱、点、网格以及 SVG 子集，在 PDF 里都是矢量路径，放大多少倍都清晰。图片以 Flate 压缩的 XObject 嵌入（PNG 由本项目解码，JPEG 直通）。
- **彩色表情仍是文字**：🧭 💡 📊 ⚠️ 优先取自系统的彩色表情字体（Segoe UI Emoji、Apple Color Emoji、Noto Color Emoji）：COLR 第 1 版的绘制图（Windows 11 带光泽的 Fluent 表情：字形裁剪的径向与线性渐变、变换、合成）每个字形做成一个 Form XObject，里面是原生径向与轴向着色，透明度变化用软蒙版；COLR 第 0 版图层是按调色板着色的矢量字形，CBDT 与 sbix 位图作为图片嵌入，每个表情都包在 `/ActualText` 段里，复制出来就是原来的字符（含 U+FE0F；U+FE0E 表示要文字样式）。
- **中文排版是默认行为**：句号、逗号、右括号与右引号不出现在行首，左括号与左引号不留在行尾；汉字与西文、数字之间自动留出四分之一字宽；两端对齐时多出的空间在空格与汉字间隙之间分配。
- **出版社想要的分页**：标题不会孤零零留在页底，段落首尾各至少两行在一起，卡片和公式放得下就保持完整，表格换页时重复表头，长代码跨页续接，脚注落在引用它的那一页底部。目录在分页前预留页码的位置，分页后回填并链接到对应页；PDF 里有同样结构的书签。
- **每次都是同一份字节**：`--deterministic`（或 `SOURCE_DATE_EPOCH`）让同一书稿两次生成的 PDF 逐字节一致：不读时钟，文档 ID 由内容计算，数学函数不用 libm、按固定运算顺序求值（`-ffp-contract=off`）。同一台机器、同样的字体下，GCC 与 Clang 构建写出的字节相同；跨机器要逐字节一致，请用 `--font`、`--mono`、`--emoji-font` 指定字体，并同时加上 `--no-system-fonts` 与 `--deterministic`。
- **快而小**：一本含中英文正文、表格、公式、图表、代码与脚注的 101 页书，在台式机上解析、排版、写出 PDF 约 45 ms，峰值内存约 12 MiB；门禁是 70 ms 与 16 MiB。书稿最大 256 MB。

## 构建

Linux、macOS（12+）、Windows（MSYS2 或 Git Bash 下的 MinGW-w64 gcc / clang）；Bash 3.2 至 5。

```sh
./build.sh build      # build/acuens-press、build/acuens-press-studio、build/libacuens_press.a
./build.sh test       # 单元测试与 Fuzz、单独编译的 PDF 边界、嵌入静态库、独立 PDF 审计器校验样书、预览台
./build.sh bench      # 百页书的耗时与峰值内存，对照门禁
./build.sh audit      # 体积、动态库、加固、符号、源码、workflow、隐私
```

只有预览台有依赖：[Acuens UI](https://github.com/acuens/ui) 1.0.0，由 `deps.lock` 锁定到不可变的 commit，归档与用到的每个文件都有 SHA-256。首次构建把它下载到 `build/_deps/acuens-ui-1.0.0`，校验通过才保留；之后的构建只重新校验缓存、不再下载。离线或使用自己的检出：`ACUENS_UI_DIR=/path/to/ui ./build.sh build`（审计仍要求它与 `deps.lock` 一致）。不跟随任何分支：只有 `./build.sh update-deps v1.2.3` 会移动锁定版本。

CLI 只链接 C 库：Windows 上仅 KERNEL32 与 UCRT，Linux 上仅 `libc.so.6`（glibc 2.34 及以上），macOS 上仅 libSystem。预览台另外链接系统的窗口库；在 Linux 上它仍只链接 `libc.so.6`，通过套接字直接说 X11 协议。

## 使用

```sh
acuens-press build book.md -o book.pdf                    # --theme paper|print|dark，--page A4|A5|Letter|16:9
acuens-press build book.md -o book.pdf --deterministic --json
acuens-press build book.md -o book.pdf --style print.css      # 打印样式表（也可在 frontmatter 写 style:）
acuens-press build book.md -o book.pdf --font body.ttf --mono mono.ttf --emoji-font emoji.ttf --no-system-fonts
acuens-press build book.md -o book.epub                   # EPUB 3.3（或 --format epub）；--embed-fonts、--no-cover
acuens-press build book.md -o book.epub --identifier urn:isbn:9780000000002 --publisher "Acuens" --json
acuens-press render book.md -o pages/ --dpi 150 --pages 1-3
acuens-press inspect book.md --json                       # 页数、字体、目录、警告
acuens-press --selftest
acuens-press --bench
acuens-press-studio book.md                               # PgUp/PgDn，Ctrl+E 导出，Ctrl+0 适配宽度，T 主题，D 双页
acuens-press-studio --snapshot shots/ book.md             # 不开窗口，导出 studio-light.png 与 studio-dark.png
```

退出码：0 成功；1 输入、输出、字体或排版失败；2 命令行错误（每个子命令都拒绝不认识的选项）。字体：优先霞鹜文楷 GB 屏幕阅读版及其等宽版，其次是系统里的中文与西文字体，表情优先用彩色表情字体；`--font`、`--mono`、`--emoji-font`，或 frontmatter 里的 `font:`、`mono:`、`emoji_font:` 可以指定其他字体，`--no-system-fonts` 则只用指定的字体。畸形输入不会让整本书失败：未闭合的围栏、容器或公式会变成正文，并附带行号警告。

## 书稿示例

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

完整语法、公式与图表参考、排版规则见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)；[examples/showcase.md](examples/showcase.md) 是一本用到全部功能的九页样书。

## 写在 Frontmatter 里的设计系统

书的外观是声明出来的，而不是写死的。Frontmatter 中的设计令牌（`primary`、`accent`、`page_bg`、`card_bg`、`ink`、`ink2`、`line`、`code_theme: dark`、`heading_style: bar`、`table_style: solid`、`figure_frame: true`、`toc_depth`、`toc_style: pill`、`strong_mark: true`）在主题之上改写配色与样式；一个都不写时，书的外观与以前完全相同。双色线性渐变（`#0D1B2A,#102A3A`）在 PDF 里是原生轴向渐变（`/ShadingType 2`），像素渲染完全一致。带 `bg:` 的 `::: cover` 是全出血封面（顶栏、徽章、引题、标题、支持行内 Markdown 的副标题、信息胶囊、玻璃态容器里的 `::: svg` 插图、底栏）；`::: svg fullbleed` 独占整页。`::: banner` 用深色渐变横幅开启一章（其中的 `#` 标题照常进入目录、书签与页眉），内嵌 `::: goal`；`::: card head=… badge=… bar=… top=… bg=… dark=true align=center` 给卡片定样式，卡片内可放分栏；`::: toc` 让目录出现在它所在的位置；`==@teal:Call==` 是彩色行内胶囊。[examples/design.md](examples/design.md) 演示了全部用法。

在此之上是出版级精排，每项都是一个独立的键：`font_synthesis: none`（全书不再描边合成伪粗体，适合只有一个字重的中文字体；粗体改用更深的墨色）、`font_size: 10pt`、`line_height: 1.72`、`margin: 19mm 17mm 18.5mm 17mm`（一到四个值，精确生效）、`density: compact`（所有组件换成出版级紧凑尺度）、带副标题的 `toc_style: tag` 与 `{.notoc}` 标题、`strong_mark: "#0F766E"`、`::: banner header="…"`、`::: note icon=none`、绝不跨行腰斩的 `[文字]{pill}` 胶囊、保留自定义图号的 `::: figure 图 1-1 …`、代码直接贴在卡片上的一体化暗色代码卡，以及会自动折行而不再相撞的封面底栏。[examples/editorial.md](examples/editorial.md) 演示了全部用法；[skills/acuens-press/SKILL.md](skills/acuens-press/SKILL.md) 是写书人（与智能体）的实战手册，[AGENTS.md](AGENTS.md) 是贡献者的操作手册。

## 打印样式表（Print CSS）

在 frontmatter 写 `style: print.css`（可用逗号列出多个）、命令行加 `--style FILE.css`（可重复），或写一个 `::: style` 块，就能给书套上标准的 W3C 打印样式表。每个块都是一个带 HTML 标签的元素（`h2`、`p`、`ul`/`li`、`table`/`thead`/`th`/`td`、`pre`、`blockquote`、`figure`、`svg`、`strong`、`em`、`code`、`a`、`span`）；类名与 id 来自 `::: div .a .b`、`::: section #x`、`::: .a`、任意容器的 `::: card .a`、表格/列表/引用/段落/代码之前的 `{.a #x widths=...}` 一行（或包住表格的 `::: table .a`）、标题属性 `{#id .a .notoc}`，以及行内 `[文字]{.a .b}`（`[文字]{#B91C1C}` 只改颜色）。每个块的 `#id`（任意字母开头，如 `#ch1`、`#front`）都是锚点；`::: a .row href=#ch1` 让整个块成为链接，`[文字](#ch1){.a}` 给链接加类名。样式表整份读入：注释、`@media print` / `all`（跳过 `screen`）、`@font-face`（`src` 列表里样式表旁的 `url()` 或 `file:///` 路径、`font-weight` 及其范围、`font-style`：同一字族的粗体与斜体文件原样使用，不再叠加合成描边或倾斜；字族列表里的第二个字体负责第一个缺的字，例如中英混排）、带 `:first`、`:left`、`:right` 的 `@page`、具名页面（`page: chap`）与六个页边距盒（`counter(page)`、`counter(pages)`）；四种组合符、`:root`、`:first-child`、`:last-child`、`:only-child`、`:nth-child()`、`:nth-last-child()`、`:not()`、`::marker`、`::before`、`::after`；`!important` 层叠，`inherit`、`initial`、`unset` 继承；带回退值的 `var()`、`calc()`；颜色可写 `#hex`、颜色名、`rgb()` / `rgba()`、`hsl()` / `hsla()` 以及 CSS Color 4 的 `rgb(15 118 110 / 20%)`；任意角度的多段 `linear-gradient()` 与 `radial-gradient()`（圆或椭圆、四种尺寸关键字、`at` 位置）都是 PDF 原生着色；`background-image: url(...)` 配合 `background-size`（`cover`、`contain`、长度）、`background-position`、`background-repeat`；`box-shadow`（外阴影与内阴影，模糊是软蒙版下的原生平滑着色）；`opacity` 作用于元素及其全部内容；`text-indent`（首行缩进 2em，或悬挂缩进 -1.5em）；四角各自的圆角（`50%` 即圆）与四边各自的边框（12 个 `border-top-width` … `border-left-color` 分写属性；不同颜色的边沿圆角按斜接线分开）、负外边距、`display: flex` 与 `grid`（同行等高）；`position: relative` 与 `absolute` 加 `z-index`（小于 0 画在正文之下，0 及以上按顺序画在最上面）；`float` 与 `clear`（正文绕排浮动块）；多栏（`column-count`、`column-width`、`column-gap`、`column-rule`、`column-span: all`，各栏均衡，超过一页时逐页排满）；`overflow: hidden`（把里面的一切裁进内边距框的圆角，跨页也一样）、表格、列表与分页控制；样式表有 `@page` 规则时页面归样式表，内置页眉页脚只在 frontmatter 要求时才画。类名对引擎没有任何含义：把书稿和样式表里的每个类名都改掉，PDF 逐字节不变。`::: svg` 图解会取样式表的 `var(--x)`、所在元素的 `color`（作 `currentColor`）以及 `.class` 规则（`fill`、`stroke`、`font-size` 等），并支持 `<radialGradient>` 与 `<linearGradient>`；属性名不区分大小写（HTML 序列化器写出的 `viewbox`、`refx`、`markerwidth` 与 `viewBox`、`refX`、`markerWidth` 等价）。亚马逊 KDP 平装书只差一份样式表：`@page { size: 6in 9in }`，在 `@page :left` / `@page :right` 里给装订侧留出镜像边距（版心取两者中较窄的宽度）。[examples/print-css.md](examples/print-css.md) 配合 [examples/print-css.css](examples/print-css.css) 演示了这些用法；没有样式表的书排版与以前完全相同。

## EPUB 3.3

同一本书排一次版，也能直出可重排的 EPUB 3.3，供 Kindle（KDP）、Apple Books、Kobo、Google Play 图书、微信读书和 Calibre 使用：`-o book.epub`（或 `--format epub`）。OCF 容器、ZIP 与 Deflate 都由引擎自己写（`src/apress_epub.c` 配合 `src/apress_deflate.c`）：`mimetype` 居首且不压缩；`content.opf`（标识符、书名、BCP 47 语言、作者、出版者、版权、简介、日期、`dcterms:modified`、两种写法的封面声明，以及只在含 SVG 的章节上标注的 `properties="svg"`）、`nav.xhtml`、`toc.ncx`；每章一个 XHTML5 文档（遇到顶层 `#` 标题、`::: section`、`::: banner` 与分页符时分章）。每个 `#id` 链接都改写到它所在的章节与锚点，id 一律是合法的 NCName（不含中文与全角标点，如 `# 为什么？` 的 id 是 `id-为什么`）且同一文档内不重复，脚注是 EPUB 3 弹出式注释，代码保留语法着色，图表与 TeX 公式由 PDF 同一份显示列表直接画成内联 SVG（行内公式以 em 计、跟随文字颜色）；书里的 `::: svg` 被整理成良构 XML（恢复 SVG 的大小写拼写，去掉脚本）。书的打印样式表作为 `author.css` 一并带上（去掉 `@page`、`@font-face` 与一切本机路径，图片打包进去，保留 `@media (prefers-color-scheme: dark)` 等特性查询），EPUB 因而与 PDF 观感一致；浅色主题的样式表若没有自己的夜间规则，末尾会自动补一段夜间模式（整页反色并保持色相，图片还原），封面文档只链接 `book.css`；`book.css` 承载主题。封面取 frontmatter 的 `cover_image:`，否则把 `::: cover`（或样式表的满版首页）按 144 dpi 绘成图片。`--embed-fonts` 嵌入字体子集；默认使用阅读器自己的字体。`identifier:`、`publisher:`、`rights:`、`description:` 填写元数据。`--deterministic` 下每次输出逐字节相同，GCC 与 Clang 构建也相同；1.1 的 PDF 与 1.0 逐字节一致。`test/epub_audit.py` 只用标准库逐项校验样书的每个 EPUB。

## 嵌入

```c
#include "acuens_press.h"

char err[256];
apress_options o = {0};
o.deterministic = 1;
apress_doc *d = apress_open_file("book.md", &o, err, sizeof err);
if (!d) { fprintf(stderr, "%s\n", err); return 1; }
printf("%d pages\n", apress_page_count(d));
apress_write_pdf(d, "book.pdf");               /* 或 apress_build_pdf：PDF 字节留在内存 */
apress_write_epub(d, NULL, "book.epub");       /* 1.1：或 apress_build_epub；apress_epub_opts 控制字体、封面与元数据 */
uint8_t *png; size_t n;
apress_render_png(d, 0, 144, &png, &n);         /* 或 apress_render_rgba、apress_render_sink */
apress_free(png);
apress_close(d);
```

链接 `build/libacuens_press.a` 即可：所有全局符号都以 `apress_` 开头，库里没有 `main`。`apress_render_sink` 把一页拆成填充、描边、矩形、图像和裁剪回调交给调用方——预览台正是这样通过 Acuens UI 画出页面的。

PDF 写入内核可以单独使用，不依赖 Markdown 解析器、排版器或任何 UI：`src/apress_pdf.c`、`src/apress_ttf_subset.c`、`src/apress_deflate.c` 加 `include/apress_pdf.h`（字体、子集化、文字、路径、图像、书签、链接）。

## 许可证

MIT。默认字体霞鹜文楷 GB 屏幕阅读版与等宽版不包含在本仓库中，它们是 SIL Open Font License 下的免费字体，从系统中查找。
