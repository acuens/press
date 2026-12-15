---
title: 个人极简软件工厂 The Minimal Software Factory
author: Acuens Press
lang: zh
header: "{title}||{chapter}"
primary: "#162436"
accent: "#0F766E"
page_bg: "#FFFFFF"
card_bg: "#F8F7F4"
ink: "#263240"
ink2: "#5A6B7C"
line: "#DCE3EB"
heading_style: bar
table_style: solid
figure_frame: true
toc_style: tag
strong_mark: "#0F766E"
font_synthesis: none
density: compact
font_size: 10pt
line_height: 1.72
margin: 19mm 17mm 18.5mm 17mm
---

::: cover
bg: #0D1B2A #0F2E3A
top_left: ACUENS · 精排出版系列
badge: R4 精排版
badge_color: #5EEAD4
pill_radius: 6
kicker: EDITORIAL PRECISION
kicker_spacing: 1.2
title: 个人极简软件工厂：四层零月租的出版级实践
subtitle: 单字重中文字体也能排出**清秀锐利**的长书：不描边、不伪粗，用**更深的墨色**与底衬标出重点。
highlight_color: #5EEAD4
pills: **字体** · 不合成粗体 | **密度** · 出版级紧凑 | **目录** · 标签风格
footer_left: Acuens Press
footer_sub: 七个主题：设计令牌、原生渐变、全出血封面、章头横幅、一体化代码卡、标签目录与行内胶囊，一本书讲完
footer_right: 2026 · 精排初版
footer_right2: examples/editorial.md
::: svg viewbox=400 120
<svg viewBox="0 0 400 120">
<rect x="10" y="10" width="380" height="100" rx="12" fill="rgba(255,255,255,0.06)" stroke="#5EEAD4" stroke-dasharray="6 4"/>
<text x="30" y="52" fill="#E2E8F0" font-size="18" font-weight="bold">Ideas → Markdown+ → PDF</text>
<text x="30" y="84" fill="#94A3B8" font-size="11">no synthetic bold · compact measures · one surface</text>
</svg>
:::
:::

# 前言

这本小书示范 R4 的精排能力。正文用的是只有一个字重的楷体：`font_synthesis: none` 关掉了描边伪粗体，**粗体**改用更深的墨色，再配上 `strong_mark` 的浅色底衬，笔画始终清秀。

## AI 时代正在发生的「信任反转」 {.notoc}

前言的小节不进入目录与书签：标题行尾写上 `{.notoc}` 即可。

::: toc 点击任意章节或小节标题可直接跳转（页码自动精确校准）
:::

::: banner bg=#162436,#1E3A52 kicker="CHAPTER 01" kicker_color=#5EEAD4 goal_bar=#F59E0B header="第 1 章 · 四层零月租个人软件工厂"
# 第 1 章 · 四层零月租个人软件工厂：从一台旧笔记本开始 {#ch01}

先把工厂的四层摆出来：采集、加工、出版、分发。每一层都只用本地工具，月租为零。

::: goal
**本章你将掌握：**四层架构 · 零月租清单 · 一键部署脚本 · 从草稿到 PDF 的全流程
:::
:::

## 1.1 四层架构 Four layers

工厂的每一层都有一个**明确的输入**与一个**明确的输出**。下面这张图用原生 SVG 画成，图号写在说明文字里，不会再被重复加上「图 N」。

::: figure 图 1-1 个人极简软件工厂四层架构
::: svg viewbox=360 110
<svg viewBox="0 0 360 110">
<rect x="10" y="20" width="70" height="60" rx="8" fill="#0F766E22" stroke="#0F766E"/>
<rect x="100" y="20" width="70" height="60" rx="8" fill="#1D4ED822" stroke="#1D4ED8"/>
<rect x="190" y="20" width="70" height="60" rx="8" fill="#B4530922" stroke="#B45309"/>
<rect x="280" y="20" width="70" height="60" rx="8" fill="#7C3AED22" stroke="#7C3AED"/>
<text x="45" y="55" font-size="12" text-anchor="middle">采集</text>
<text x="135" y="55" font-size="12" text-anchor="middle">加工</text>
<text x="225" y="55" font-size="12" text-anchor="middle">出版</text>
<text x="315" y="55" font-size="12" text-anchor="middle">分发</text>
</svg>
:::
:::

- **采集层**：浏览器剪藏与语音备忘，统一落成 Markdown。
- **加工层**：本地模型整理提纲，人只做**判断**与**取舍**。
- **出版层**：`acuens-press` 把 Markdown+ 排成矢量 PDF。
- **分发层**：静态托管与邮件订阅，零月租。

| 层 Layer | 工具 Tool | 状态 Status | 月租 Cost |
|:---|:---|:---:|---:|
| 采集 | 浏览器剪藏 + 语音备忘 | [A 轨 · 已上线]{pill} | 0 |
| 加工 | 本地模型 + 提纲模板 | [B 轨 · 已上线]{pill} | 0 |
| 出版 | acuens-press | [C 轨 · 试运行]{badge} | 0 |
| 分发 | 静态托管 + 邮件 | [D 轨 · 规划中]{pill @amber} | 0 |

## 1.2 一键部署 One script

::: card dark=true badge="BASH / SHELL" 一键部署脚本
```bash
./build.sh build && ./build.sh test
./build/acuens-press build book.md -o book.pdf --deterministic
```
:::

::: columns
::: col
::: card head=#0F766E,#0D9488 badge=本地 采集与加工
旧笔记本 + 本地模型：**零月租**，数据不出门。
:::
:::
::: col
::: card head=#1D4ED8 badge=静态 出版与分发
PDF 与网页同源：**一次写作**，两种交付。
:::
:::
:::

::: note icon=none ✅ 纯文字标题：标题自带图标时不再画默认圆圈
提示框可以写 `icon=none`，标题靠左对齐。
:::

::: tip
紧凑密度下，正文、列表、标题、横幅、提示框、卡片、表格、代码与图注都换成出版级尺度。
:::

成本的估算很简单：

$$C_{month} = \sum_{i=1}^{4} c_i = 0$$

# 附录 精排检查清单

1. 单字重中文字体：写 `font_synthesis: none`。
2. 长书：写 `density: compact`，再按需要调 `font_size` 与 `line_height`。
3. 页边距可写四个值：上、右、下、左，精确生效。

## 附录小节不入目录 {.notoc}

附录只收录顶层条目，不展开子节。
