---
title: 印刷样式表 Print CSS
author: acuens/press
lang: zh
style: print-css.css
---

::: div .cover
::: div
[Acuens Press · R5]{.kicker}

# 用标准 CSS 排一本书 {.notoc}

变量、网格、弹性布局、多段渐变、四角圆角、页边距盒与具名页面：同一份样式表，浏览器怎样打印，这里就怎样排。
:::
::: div .tags
[🧭 导航 Navigate]{.tag} [💡 提示 Tips]{.tag} [📊 图表 Charts]{.tag}
:::
:::

::: section .chapter
::: div .chapter-head
## 第 1 章 · 标准 CSS {.notoc}

样式表只认标准的选择器与属性：类名对引擎没有任何意义。
:::

## 1.1 继承、层叠与变量

正文的颜色来自 `@media print` 里的 `body`，强调用 [渐变高亮]{.hl}，品牌色出自 `:root` 的 `--brand`：[CSS 变量]{.ok}，警示用 [#B91C1C]{#B91C1C}。

::: div .callout
`::before` 的文字由 `content` 给出，颜色与粗细取它自己的规则。
:::

## 1.2 网格与弹性布局

::: div .grid
::: div .card
::: div .card-head
[Deribit · 下单界面]{.title} [Crypto]{.badge}
:::
::: div .card-body
网格的一行卡片等高：`align-items` 默认 `stretch`。
:::
:::
::: div .card
::: div .card-head
[IBKR · 期权链]{.title} [US Equity]{.badge}
:::
::: div .card-body
`.card + .card` 换一种渐变；`overflow: hidden` 让圆角裁住标题条。第二张卡片的文字更长，网格仍让两张卡片一样高。
:::
:::
:::

{.steps}
- 选择到期日
- 选择行权价
- 确认权利金

## 1.3 表格

{.data}
| 参数 | 数值 | 说明 |
|---|--:|---|
| 行权价 | [100.5]{.num} | 买方的权利价格 |
| 权利金 | [3.2]{.num} | 期权价格 |
| 到期 | [30 天]{.num} | 剩余期限 |

## 1.4 彩色表情

原生矢量彩色表情（COLR / CPAL）：🧭 💡 📊 ⚠️ ✍️ 🔵 🟢 📐，复制出来仍是原来的字符。

## 1.5 SVG 跟随样式表

::: figure 图 1-1 节点的填充取所在元素的 --brand，描边取它的 color
::: div .figure-tint
::: svg viewbox=320 90
<defs>
  <marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="6" markerHeight="6" orient="auto"><path d="M0 0 L10 5 L0 10 z" fill="#64748B"/></marker>
  <linearGradient id="fade" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="var(--brand)"/><stop offset="100%" stop-color="#FDE68A"/></linearGradient>
</defs>
<g transform="translate(10,15)">
  <rect class="node" x="0" y="0" width="80" height="40" rx="6"/>
  <text class="lbl" x="40" y="25" text-anchor="middle">Markdown+</text>
  <line x1="84" y1="20" x2="116" y2="20" stroke="#64748B" stroke-width="1.5" marker-end="url(#arrow)"/>
  <g transform="translate(120,0)">
    <rect x="0" y="0" width="80" height="40" rx="6" fill="url(#fade)"/>
    <text x="40" y="25" text-anchor="middle" fill="#162436" font-size="9">CSS</text>
  </g>
  <line x1="204" y1="20" x2="236" y2="20" stroke="#64748B" stroke-width="1.5" marker-end="url(#arrow)"/>
  <g transform="translate(240,0) rotate(0)">
    <rect class="node" x="0" y="0" width="60" height="40" rx="6"/>
    <text class="lbl" x="30" y="25" text-anchor="middle">PDF</text>
  </g>
</g>
:::
:::
:::

::: div .summary
### 本章小结

::: div .grid
::: div
[做法]{.ok}

- 标准选择器与属性
- 变量与渐变
:::
::: div
[避免]{.no}

- 依赖某个类名
- 手写坐标
:::
:::
:::
:::

::: section .chapter2
::: div .chapter-head
## 第 2 章 · 完整的印刷 CSS {.notoc}

径向渐变、阴影、透明度、首行缩进、浮动、绝对定位、多栏与背景图：仍然只是标准属性。
:::

## 2.1 径向渐变与阴影

::: div .orbs
::: div .orb
[circle at 30% 30%]{.orb-label}
:::
::: div .orb .orb-ellipse
[ellipse]{.orb-label}
:::
::: div .orb .orb-ring
[background-image]{.orb-label}
:::
:::

::: div .lift
`box-shadow: 0 4pt 10pt rgba(0, 0, 0, 0.18)`：一层柔和的矢量阴影；颜色可以写成 [hsl(174 78% 26%)]{.hsl} 或 [rgb(15 118 110 / 60%)]{.rgba}。
:::

## 2.2 首行缩进、浮动与清除

::: div .float-note
**浮动**：这一块在左边，后面的段落绕着它排，过了它的底边就恢复整行宽度。
:::

{.indent}
中文书的段落常用两个字的首行缩进。这一段的第一行缩进 2em，后面几行从行首开始；它和左边的浮动块并排，每一行都量过浮动块还剩多少空间，浮动结束的下一行立刻回到整栏宽度。再多写一些字，让它比浮动块更高，好看到绕排结束后的整行。

{.cleared}
`clear: both` 让这一段从所有浮动的下面开始。

## 2.3 绝对定位与层叠

::: div .stage
::: div .stamp
z-index: 10
:::
::: div .ring
盖章
:::
这个框是 `position: relative`：右上角的标签用 `position: absolute` 放在它的内边距框里，`z-index: 10` 画在一切之上；淡色圆环 `z-index: -1` 画在框的底色之上、文字之下。框的 `opacity: 0.92` 乘到它和里面所有内容上。
:::

## 2.4 多栏

::: div .twocol
### 跨栏的小标题 {.span-all}

多栏把内容按栏宽排好，再平均分到各栏：总高度放得下一页时各栏等高，标题不会落在栏底。`column-rule` 在两栏之间画一条细线，`column-span: all` 的标题横跨全部栏。

第二段继续：列的数量来自 `column-count`，也可以由 `column-width` 推出；栏距默认 1em。长内容超过一页时，先把一页的各栏排满，再到下一页继续。

第三段：每一栏里的行仍然按中文规则断行，标点不出现在行首；这里只是一个演示，让分栏看得见。
:::

::: figure 图 2-1 小写的 SVG 属性（viewbox、refx、markerwidth）与 radialGradient
::: svg viewbox=320 80
<defs>
  <marker id="tip" viewbox="0 0 10 10" refx="9" refy="5" markerwidth="6" markerheight="6" orient="auto"><path d="M0 0 L10 5 L0 10 z" fill="#C2410C"/></marker>
  <radialgradient id="glow" cx="50%" cy="50%" r="50%" fx="35%" fy="35%"><stop offset="0" stop-color="#FDE68A"/><stop offset="1" stop-color="#C2410C"/></radialgradient>
</defs>
<circle cx="40" cy="40" r="30" fill="url(#glow)"/>
<line x1="80" y1="40" x2="230" y2="40" stroke="#C2410C" stroke-width="2" marker-end="url(#tip)"/>
<circle cx="275" cy="40" r="30" fill="url(#glow)"/>
</svg>
:::
:::
:::

::: section .chapter3 #ch3
::: div .chapter-head
## 第 3 章 · 商业排版 {.notoc}
:::

票据、海报、名片：圆角卡片里的横幅、四色描边、栏中的卡片、整行可点的目录。

## 3.1 圆角裁剪与负外边距 {#pass}

::: div .pass
::: div .pass-main
**SHA → TYO**

登机 08:40 · 座位 4A · 经济舱
:::
::: div .pass-stub
::: div .stub-top
登机口 12
:::
座位 4A
:::
:::

`overflow: hidden` 把网格的格子裁进卡片 10pt 的圆角；右侧票根的横幅用 `margin: -10pt -12pt 8pt` 顶到边上，同样被圆角裁齐。卡片下的阴影是平滑的原生着色。

## 3.2 四色斜接边框 {#hud}

::: div .hud
`border-top: 3pt solid #EC4899` 与 `border-left-color` 各自着色，沿圆角按 CSS 的斜接线分开，没有灰色的残角。
:::

## 3.3 栏中的卡片 {#cards}

::: div .cards3
::: div .mini
白底卡片在深色的三栏容器里：底色先画，文字在上。
:::
::: div .mini
`column-count: 3` 把卡片分到三栏。
:::
::: div .mini
每张卡片都看得见自己的文字。
:::
:::

## 3.4 整行链接 {#links}

::: a .toc-row href=#pass
[3.1]{.toc-num} [圆角裁剪与负外边距]{.toc-name}
:::

::: a .toc-row href=#hud
[3.2]{.toc-num} [四色斜接边框]{.toc-name}
:::

::: a .toc-row href=#cards
[3.3]{.toc-num} [栏中的卡片]{.toc-name}
:::

每一行都是一个 `::: a href=#id`：整行可点。回到[本章开头](#ch3){.back}。
:::
