---
title: 期权实战手册 Options in Practice
author: Acuens Press
lang: zh
primary: "#162436"
accent: "#0F766E"
page_bg: "#FFFFFF"
card_bg: "#F8F7F4"
ink: "#263240"
ink2: "#5A6B7C"
line: "#DCE3EB"
code_theme: dark
heading_style: bar
table_style: solid
figure_frame: true
toc_depth: 2
toc_style: pill
strong_mark: true
---

::: cover
bg: #0D1B2A #102A3A
top_left: ACUENS · 金融工程系列
badge: 2026 版
badge_color: #5EEAD4
kicker: OPTIONS IN PRACTICE
title: 期权实战手册：从定价到对冲的完整路线图
subtitle: 用**可复现的代码**与**真实盘口数据**，把 Black-Scholes、希腊字母与波动率曲面讲透。
highlight_color: #5EEAD4
pills: **适合** · 量化开发者 | **篇幅** · 2 章 2 图 | **代码** · Python + C
footer_left: Acuens Press
footer_sub: 设计系统示例 Design system sample
footer_right: acuens-press 1.0.0
footer_right2: examples/design.md
::: svg viewbox=400 160
<svg viewBox="0 0 400 160">
<defs><marker id="arrow" markerWidth="4"><path d="M0,0 L6,3 L0,6 Z" fill="#F59E0B"/></marker></defs>
<rect x="10" y="10" width="380" height="140" rx="10" fill="rgba(255,255,255,0.06)" stroke="#5EEAD4" stroke-dasharray="6 4"/>
<path d="M20 130 C 120 120, 200 40, 370 30" stroke="#5EEAD4" stroke-width="3" fill="none" marker-end="url(#arrow)"/>
<text x="30" y="42" fill="#E2E8F0" font-size="16" font-weight="bold">Call &amp; Put &lt;payoff&gt;</text>
</svg>
:::
:::

# 前言 Preface

这是一本**实战**书：正文段落里的**粗体**带一层浅色底衬（`strong_mark: true`）。行内胶囊 ==@teal:Call==、==@red:Put==、==@amber:注意==、==@blue:IBKR==、==@navy:核心== 与 ==#7C3AED:自定义== 直接写在句子里。

::: toc
:::

::: banner bg=#162436,#1E3A52 kicker="CHAPTER 01" kicker_color=#5EEAD4 goal_bar=#F59E0B
# 第 1 章 · 期权的本质 {#ch01}

翻开传统金融教科书，前三页就是偏微分方程。本章换一种方式：先看盘口，再看公式。

::: goal
**本章你将掌握：**四种基本头寸 · 到期盈亏图 · 内在价值与时间价值
:::
:::

## 1.1 两个账户 Two accounts

::: columns
::: col
::: card head=#0F766E,#0D9488 badge=Crypto Deribit 账户
BTC 期权以币本位结算，最小 0.1 张[^deribit]。
:::
:::
::: col
::: card head=#1D4ED8 badge="US Equity" IBKR 账户
美股期权每张 100 股，T+1 结算。
:::
:::
:::

::: card bar=#162436 实战算账卡：一张备兑看涨的完整盈亏
买入 100 股 × $50，卖出行权价 55 的看涨期权，收入权利金 $2。
:::

::: card top=#162436 本章复盘 Review
::: columns
::: col
**核心带走清单** 头寸、盈亏、希腊字母。
:::
::: col
**本章避坑警钟** 别在财报前裸卖期权。
:::
:::
:::

::: card dark=true badge=Python 暗黑代码卡 Dark code card

```python
def payoff(s, k):
    return max(s - k, 0.0)  # a call at expiry
```
:::

::: card align=center 居中公式卡 Centred formula
$$C = S\,N(d_1) - K e^{-rT} N(d_2)$$
:::

::: warning bg=#FFF7ED bar=#C2410C 一个很长的提示标题：标题在单行过长时会在卡片内部安全折行，绝不冲出右边界 A very long callout title wraps
提示正文 The body of the callout.
:::

## 1.2 表格、图与公式 Tables, figures, math

| 头寸 Position | 到期价值 Value | 方向 View |
|:---|:---:|---:|
| 买入看涨 Long call | `\|S-K\|⁺` | 看多 Bullish |
| 卖出看跌 Short put | $-\max(K-S,0)$ | 看多 Bullish |
| 价差 Spread | `a\|b` | 中性 Neutral |

::: figure 到期盈亏三角：虚线描边、半透明填充、带箭头的坐标轴、旋转的纵轴标签与等宽注记 Payoff at expiry
::: svg viewbox=300 140
<svg viewBox="0 0 300 140">
<defs><marker id="axis" markerWidth="5"><path d="M0,0 L6,3 L0,6 Z" fill="#B91C1C"/></marker></defs>
<polygon points="30,120 150,20 280,120" fill="#0F766E33" stroke="#0F766E" stroke-dasharray="5,3"/>
<line x1="30" y1="130" x2="280" y2="130" stroke="#263240" marker-end="url(#axis)"/>
<text x="14" y="80" transform="rotate(-90 14 80)" font-size="11" fill="#263240" text-anchor="middle">P&amp;L (USD)</text>
<text x="150" y="100" font-family="monospace" font-size="10" text-anchor="middle">K=100 &#x2192; T</text>
</svg>
:::
:::

花体字母 $\mathcal{B}, \mathcal{E}, \mathcal{F}_t, \mathcal{H}, \mathcal{I}, \mathcal{L}, \mathcal{M}, \mathcal{R}$，宽帽 $\widehat{f+g}$ 与 $\widetilde{xyz}$，以及 $\text{P\&L} = 100\%$。

::: chart
type: line
title: 八条序列的图例自动换行 A legend of eight series wraps
x: 1, 2, 3, 4
series "Alpha" #A84C12: 1, 2, 3, 4
series "Beta" #1F5E4B: 2, 3, 4, 5
series "Gamma" #3A6EA5: 3, 4, 5, 6
series "Delta" #6E4BA0: 4, 5, 6, 7
series "Epsilon" #B5651D: 5, 6, 7, 8
series "Zeta" #A3321F: 6, 7, 8, 9
series "Eta" #0F766E: 7, 8, 9, 10
series "Theta" #7C3AED: 8, 9, 10, 11
:::

### 1.2.1 不进目录的三级标题 Not in the contents (toc_depth: 2)

全书完 The end.

::: svg fullbleed viewbox=595 842
<svg viewBox="0 0 595 842">
<rect x="0" y="0" width="595" height="842" fill="#0D1B2A"/>
<text x="297" y="420" font-size="36" fill="#F59E0B" text-anchor="middle">Acuens Press</text>
</svg>
:::

[^deribit]: 栏内脚注会出现在页底 A footnote inside a column reaches the page's foot.
