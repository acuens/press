---
title: Acuens Press 出版样书
subtitle: 纯文本书稿，百毫秒直出真矢量 PDF
author: Acuens
date: 2026-12-14
lang: zh-CN
toc: true
number_headings: true
equation_numbers: false
---

::: cover
badge: 出版样书 · Showcase
这本样书由一份纯文本书稿排出：封面、目录、卡片、双栏、跨页长表、代码、公式、图表与矢量图解，全部来自同一个只有几百 KB 的 C99 程序。
This book is laid out from one plain-text manuscript by a C99 program of a few hundred kilobytes: no browser, no TeX.
:::

# 为什么是 Acuens Press

写书的人只想写字，出版的人只想要一份干净的 PDF。传统的路线要么装上数百 MB 的无头浏览器，要么装上数 GB 的 TeX 发行版；Acuens Press 把这条路缩短成一个命令：书稿进去，页面出来，文字可选可搜，放大多少倍都不会模糊[^vector]。

Acuens Press turns a Markdown+ manuscript into true vector PDF 1.7. Text stays text: every glyph is subset from the font and mapped back to Unicode, so search and copy work in any viewer. Pages are paths, not pictures.

::: important 设计原则 Principles
一个程序、零依赖、确定性输出：同一份书稿在同一台机器上两次生成的 PDF 逐字节一致。
One program, no dependency, the same bytes every time.
:::

## 两条路线的对比

::: columns
::: col
::: card 传统路线 The usual way
- 安装无头浏览器或 TeX 发行版
- 用 HTML 或宏包描述版面
- 生成一份 PDF 往往需要数秒
- 中文需要额外配置字体与断行
:::
:::
::: col
::: card Acuens Press
- 一个命令行程序，几百 KB
- 用 Markdown+ 描述书籍结构
- 一百页的书在百毫秒内完成
- 中文避头尾与中西文间距是默认行为
:::
:::
:::

::: warning 注意 Mind the fonts
默认正文字体是霞鹜文楷 GB 屏幕阅读版，等宽字体是它的等宽版本。系统中没有时会自动回退到其他中文与西文字体，也可以用 `--font` 与 `--mono` 明确指定。
:::

# 排版细节 Typography

## 中文与西文

中文段落按照常见的出版规则断行：句号、逗号、右括号与右引号不会出现在行首，左括号与左引号不会留在行尾。中文与西文、数字之间自动留出四分之一字宽的空隙，例如 C99、PDF 1.7 与 100 页，无需手动加空格。段落两端对齐时，多出的空间优先分给西文单词之间的空格，其余平均分给汉字之间的间隙。

Latin text wraps at spaces and stretches its spaces when a line is justified. Words that are longer than a line, such as `apress_pdf_text_ex_with_a_very_long_identifier`, break where they must. Inline styles combine freely: **bold**, *italic*, ==highlight==, ~~strike~~, `code`, and links such as [the contents](#为什么是-acuens-press) or <https://github.com/acuens>.

> 好的版面让读者忘记版面本身。排版是为了阅读，而不是为了被看见。
> Good typography is invisible: it serves the reading, not the eye.

## 列表与脚注

1. 标题自动编号，并与下一段保持在同一页[^keep]；
2. 段落至少两行留在页底、两行带到下页，避免孤行与寡行；
3. 卡片、公式与图框尽量保持完整，放不下时整体移到下一页：
   - 跨页的长表在每一页重复表头；
   - 超长的代码块可以跨页续接。
4. 目录页码在分页之后精确回填，并且可以点击跳转。

- [x] 封面、目录、页眉页脚
- [x] 表格、代码、公式、图表、矢量图解
- [ ] 更多语言的断行规则

# 长表格 Long tables

下面这张表列出一份看涨期权在到期时的盈亏，行权价 100，权利金 8。它跨越两页，第二页会重复表头。

| 到期价格 $S_T$ | 买入看涨 Long Call | 卖出看涨 Short Call | 买入看跌 Long Put | 跨式组合 Straddle |
|--:|--:|--:|--:|--:|
| 60 | -8 | 8 | 32 | 24 |
| 63 | -8 | 8 | 29 | 21 |
| 66 | -8 | 8 | 26 | 18 |
| 69 | -8 | 8 | 23 | 15 |
| 72 | -8 | 8 | 20 | 12 |
| 75 | -8 | 8 | 17 | 9 |
| 78 | -8 | 8 | 14 | 6 |
| 81 | -8 | 8 | 11 | 3 |
| 84 | -8 | 8 | 8 | 0 |
| 87 | -8 | 8 | 5 | -3 |
| 90 | -8 | 8 | 2 | -6 |
| 92 | -8 | 8 | 0 | -8 |
| 94 | -8 | 8 | -2 | -10 |
| 96 | -8 | 8 | -4 | -12 |
| 98 | -8 | 8 | -6 | -14 |
| 100 | -8 | 8 | -8 | -16 |
| 102 | -6 | 6 | -8 | -14 |
| 104 | -4 | 4 | -8 | -12 |
| 106 | -2 | 2 | -8 | -10 |
| 108 | 0 | 0 | -8 | -8 |
| 110 | 2 | -2 | -8 | -6 |
| 112 | 4 | -4 | -8 | -4 |
| 114 | 6 | -6 | -8 | -2 |
| 116 | 8 | -8 | -8 | 0 |
| 118 | 10 | -10 | -8 | 2 |
| 120 | 12 | -12 | -8 | 4 |
| 123 | 15 | -15 | -8 | 7 |
| 126 | 18 | -18 | -8 | 10 |
| 129 | 21 | -21 | -8 | 13 |
| 132 | 24 | -24 | -8 | 16 |
| 135 | 27 | -27 | -8 | 19 |
| 138 | 30 | -30 | -8 | 22 |
| 141 | 33 | -33 | -8 | 25 |
| 144 | 36 | -36 | -8 | 28 |
| 147 | 39 | -39 | -8 | 31 |
| 150 | 42 | -42 | -8 | 34 |

列宽由内容自动决定：数字列靠右对齐，表头加粗并带一条强调色的下划线，奇数行带有浅色斑马纹。

# 代码 Code

围栏代码块带有语言徽章与语法着色，支持 C、Python、Bash、JSON、SQL、JavaScript 与 Rust。下面是本书使用的压缩器中计算 Adler-32 校验和的函数：

```c
/* Adler-32 (RFC 1950): two running sums modulo 65521 */
uint32_t apress_adler32(uint32_t adler, const uint8_t *p, size_t n) {
    uint32_t a = adler & 0xFFFF, b = adler >> 16;
    while (n > 0) {
        size_t k = n < 5552 ? n : 5552; /* no overflow before the modulo */
        n -= k;
        while (k--) {
            a += *p++;
            b += a;
        }
        a %= 65521u;
        b %= 65521u;
    }
    return (b << 16) | a;
}
```

```python
# the same check in Python, to compare the bytes
import zlib
data = open("book.pdf", "rb").read()
print(hex(zlib.adler32(data)), len(data))
```

```bash
# build a book, then check it
acuens-press build book.md -o book.pdf --deterministic --json
sha256sum book.pdf
```

```json
{"schema": "acuens-press/1", "pages": 12, "deterministic": true}
```

```sql
SELECT chapter, COUNT(*) AS pages FROM book GROUP BY chapter ORDER BY chapter;
```

# 数学 Mathematics

公式用 TeX 的写法，排成真正的矢量：分数线、根号与伸缩括号都是路径，而不是位图。行内公式如 $e^{i\pi} + 1 = 0$、$\sqrt[3]{x^2 + y^2}$ 与 $\sum_{k=1}^{n} k = \frac{n(n+1)}{2}$ 与正文对齐。

## Black-Scholes 期权定价

在无套利与连续对冲的假设下，欧式看涨期权的价格满足偏微分方程

$$
\frac{\partial V}{\partial t} + \frac{1}{2}\sigma^2 S^2 \frac{\partial^2 V}{\partial S^2} + r S \frac{\partial V}{\partial S} - r V = 0 \tag{1}
$$

它的解是

$$
C = S_0 N(d_1) - K e^{-rT} N(d_2), \qquad d_{1,2} = \frac{\ln(S_0/K) + \left(r \pm \frac{\sigma^2}{2}\right) T}{\sigma \sqrt{T}} \tag{2}
$$

其中 $N(x)$ 是标准正态分布的累积分布函数：

$$
N(x) = \frac{1}{\sqrt{2\pi}} \int_{-\infty}^{x} e^{-t^2/2} \, dt \tag{3}
$$

## 矩阵与分段函数

两个资产收益率的协方差矩阵与组合方差：

$$
\Sigma = \begin{pmatrix} \sigma_1^2 & \rho \sigma_1 \sigma_2 \\ \rho \sigma_1 \sigma_2 & \sigma_2^2 \end{pmatrix}, \qquad \sigma_p^2 = w^\top \Sigma w \tag{4}
$$

到期盈亏是一个分段函数：

$$
\Pi(S_T) = \begin{cases} -c & S_T \le K \\ S_T - K - c & S_T > K \end{cases}, \qquad \lim_{n \to \infty} \left(1 + \frac{1}{n}\right)^n = e \tag{5}
$$

希腊字母与常用符号：$\alpha, \beta, \gamma, \Delta, \Theta, \Omega$，以及 $\le, \ge, \ne, \approx, \infty, \partial, \nabla, \in, \subseteq, \to, \Rightarrow$。即使字体缺少某个数学符号，大型算符、根号与括号也总是以矢量路径画出，不会出现豆腐块。

# 图表 Charts

图表用几行纯文本声明：类型、标题、坐标轴与数据序列。刻度自动取整，网格是虚线，零轴加粗。

::: chart
type: line
title: Call Option Payoff at Expiry (K = 100, Premium = 8)
xlabel: Underlying Price S_T
ylabel: P&L (USD)
zero_line: true
x: 70, 80, 90, 100, 108, 120, 130, 140
series "Long Call" #A84C12: -8, -8, -8, -8, 0, 12, 22, 32
series "Short Call" #1F5E4B: 8, 8, 8, 8, 0, -12, -22, -32
:::

::: chart
type: bar
title: 示例数据：四个季度的收入与成本 Sample quarters
ylabel: 万元
labels: true
x: Q1, Q2, Q3, Q4
series "收入 Revenue" #A84C12: 120, 150, 135, 180
series "成本 Cost" #1F5E4B: 80, 95, 90, 110
:::

::: chart
type: area
title: 标准正态分布密度 The standard normal density
xlabel: x
x: -3, -2.5, -2, -1.5, -1, -0.5, 0, 0.5, 1, 1.5, 2, 2.5, 3
series "N(0, 1)" #3A6EA5: 0.0044, 0.0175, 0.054, 0.1295, 0.242, 0.3521, 0.3989, 0.3521, 0.242, 0.1295, 0.054, 0.0175, 0.0044
:::

# 矢量图解 Diagrams

`::: svg` 块直接写几行 SVG：路径、矩形、圆、直线与文字。它们原样成为 PDF 里的矢量路径，在预览台里同样清晰。

::: figure Acuens Press 的处理流程 The pipeline
::: svg viewbox=520 170
<rect x="10" y="55" width="110" height="56" rx="10" fill="card" stroke="accent" stroke-width="2"/>
<text x="65" y="88" font-size="15" text-anchor="middle" fill="ink">Markdown+</text>
<path d="M124 83 L168 83" stroke="accent" stroke-width="2.5" fill="none"/>
<path d="M162 76 L174 83 L162 90 Z" fill="accent"/>
<rect x="178" y="55" width="110" height="56" rx="10" fill="card" stroke="green" stroke-width="2"/>
<text x="233" y="80" font-size="14" text-anchor="middle" fill="ink">分页排版</text>
<text x="233" y="98" font-size="11" text-anchor="middle" fill="ink2">layout</text>
<path d="M292 83 C320 83 320 30 350 30" stroke="green" stroke-width="2" fill="none"/>
<path d="M292 83 L350 83" stroke="green" stroke-width="2" fill="none"/>
<path d="M292 83 C320 83 320 136 350 136" stroke="green" stroke-width="2" fill="none"/>
<rect x="352" y="12" width="150" height="36" rx="18" fill="accent"/>
<text x="427" y="35" font-size="13" text-anchor="middle" fill="page">PDF 1.7</text>
<rect x="352" y="65" width="150" height="36" rx="18" fill="green"/>
<text x="427" y="88" font-size="13" text-anchor="middle" fill="page">PNG</text>
<rect x="352" y="118" width="150" height="36" rx="18" fill="ink2"/>
<text x="427" y="141" font-size="13" text-anchor="middle" fill="page">Studio 预览</text>
<circle cx="65" cy="140" r="6" fill="accent"/>
<text x="78" y="145" font-size="11" fill="ink2">一份书稿 One manuscript</text>
:::
:::

同一棵页面显示树同时输出到 PDF、PNG 与预览台，三者的几何完全一致。

# 结语 Afterword

这本样书本身就是测试的一部分：构建脚本会把它排成 PDF 与 PNG，再用一个独立的 Python 校验器逐个对象检查交叉引用表、解压每一个 Flate 流、核对字体子集的表校验和，并从 ToUnicode 映射里把中英文正文完整地还原出来。

This book is part of the tests: the build lays it out, then an independent checker reads every object of the PDF and gets the text back through the ToUnicode maps.

[^vector]: 矢量的意思是：文字是字形轮廓，图形是路径，放大时由阅读器重新绘制。Vector means outlines and paths, redrawn at any zoom.
[^keep]: 标题不会孤零零地留在页底。A heading never stays alone at the bottom of a page.
