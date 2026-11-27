# Yumu Studio — Editorial Grid / Magazine Redesign (historical)

> Historical design note. The current interface direction is
> [`APPLE_DESIGN.md`](APPLE_DESIGN.md); the Editorial mockup is no longer the
> runtime UI specification.

> 從零開始、以印刷雜誌為隱喻的桌面轉寫工作室。12 欄瑞士網格、油墨／紙張＋點綴粉、零圓角髮絲線。

## 設計定位

- **風格：** Swiss Modernism 2.0 × Editorial Grid / Magazine（ui-ux-pro-max `style` 域準推薦）
- **隱喻：** 轉寫 = 排版工坊 `TRANSCRIPTION ATELIER`，工作區 = 稿紙／校樣，時間軸 = 索引尺
- **網格：** 12 欄、`repeat(12, 1fr)`、`gap: 1rem (16px)`，8pt 基準間距，數學比例
- **版面比：** 功能區 7:5（Preview 領銜視覺 7 欄 / Manuscript 5 欄），時間軸跨 12 欄滿版

## 色彩 — Editorial Ink + Paper + Accent Pink

| Token | Light (Paper) | Dark (Midnight) | 用途 |
|---|---|---|---|
| `windowBg` | `#FAFAFA` | `#0A0A0B` | 窗口紙張 |
| `topBarBg` | `#FFFFFF` | `#18181B` |  masthead / 紙卡 |
| `panelBg` | `#FFFFFF` | `#1C1C1F` | 卡面 |
| `panelHover` | `#F4F4F5` | `#27272A` | 懸停 |
| `timelineBg` | `#F4F4F5` | `#141416` | 時間軸紙 |
| `border` | `#E4E4E7` | `#27272A` | 1px 髮絲線 |
| `borderSoft` | `#F1F1F3` | `#1F1F23` | 柔和分隔 |
| `inputBorder` | `#D4D4D8` | `#3F3F46` | 輸入框 |
| `accent` | `#EC4899` | `#EC4899` | 主行動粉 |
| `accentHover` | `#DB2777` | `#F472B6` |  |
| `navActiveBg` | `#18181B` | `#FAFAFA` | 反白索引態（油墨反轉） |
| `text` | `#09090B` | `#FAFAFA` | 油墨 |
| `textSecond` | `#71717A` | `#A1A1AA` | 次要 mono |
| `textMuted` | `#A1A1AA` | `#71717A` | 註腳 |
| `wave` | `#18181B` | `#3F3F46` | 波形待播 |
| `wavePlayed` | `#EC4899` | `#EC4899` | 已播（粉） |
| `grid` | `#E4E4E7` | `#27272A` | 尺標 |

> 紙張偏暖白、油墨近黑、僅一個高飽和粉作高光，符合雜誌「一個重點色」原則。

## 字體 — 印刷三層級

| 層級 | 字體 | Google Fonts | 用途 |
|---|---|---|---|
| **Display / Masthead** | Libre Bodoni 700 | `Libre Bodoni:wght@700` | `YUMU STUDIO` 字標，緊追蹤 -0.8px |
| **Body UI** | Public Sans 400–600 | `Public Sans:wght@300…700` | 介面文、表格正文 |
| **Mono / Ledger** | JetBrains Mono 400–600 | `JetBrains Mono` | Kicker、Folio、時間碼、表頭 |

- 中文回退：`Noto Sans TC` / `Source Han Sans` / 系統黑體
- 行高 `1.5–1.6`，表頭 mono 7–7.5pt / 1.1px 追蹤全大寫

## 排版系統

- **Heavy rule：** 3px 油墨實線（masthead 頂、卡面 `border-top: 2.5px solid ink`）
- **Hairline：** 1px `#E4E4E7 / #27272A`，用於欄間、分節、工具條內分隔
- **圓角：** 全 0 — 嚴格印刷式直角，僅狀態膠囊保留 0（原 14px → 0）
- **字距：** kicker `1.2–1.4px` + 全大寫，表頭 `1px`
- **間距系統：** `--space-*` 4/8/16/24/32/48/64，與 12 欄 gap 同步

## 版心結構（Qt Widgets 實現）

```
┌─ ruleHeavy 3px ──────────────────────────────────────┐
│ VOL.02 — TRANSCRIPTION ATELIER │ YUMU STUDIO │ 2026 EDITION v2.0 │
├─ ruleHairline 1px ───────────────────────────────────┤
│ FILE · TOOLS │ ISSUE 02 / P.01 — WORKSPACE │ ● WAITING FOR VIDEO │
├──────────────────────────────────────────────────────┤
│ INDEX │ 7:5 Split                                   │  <- QSplitter handle 12px 髮絲柱
│ 01 — WORKSPACE (ink)  │ 01—FEATURE / PREVIEW — Lead │ 01—MANUSCRIPT / Subtitles — Ledger │
│ 02 — SETTINGS         │ [videoPreview 16:9 canvas]  │ [subtitleTable folio ledger]       │
│ — P.01                │ low-res · FPS · HW        │ microBtn 髮絲按鈕列                │
│ YUMU STUDIO 2026      ├─────────────────────────────┼──────────────────────────────────┤
│                       │ 02—INDEX / RULER   Timeline — Waveform Ledger │ RULER 1×–64× ALT+NUDGE │
│                       │ hairline │ [WaveformWidget ledger + playhead pink]            │
└───────────────────────┴────────────────────────────────────────────────────────────────┘
│ colophon statusBar — mono 7.5pt, border-top 1px hairline                               │
```

### 關鍵重構檔案

- `src/uitheme.h` — Token 註解改「Editorial Grid / Magazine」
- `src/uitheme.cpp` — `makeLight/MakeDark` 全換紙／午夜值；QSS 重寫為髮絲線＋直角＋mono/serif 分層
- `src/mainwindow.h` — 新增 `brandKicker/editionLabel/folioLabel/previewKicker/editorKicker/timelineKicker/count` 成員
- `src/mainwindow.cpp:81` `buildTopBar()` — 3 層 masthead（heavy→wordmark→hairline→index row）
- `src/mainwindow.cpp:197` `buildNavRail()` — 脊背索引 78px，INDEX + 01/02 + folio + colophon
- `src/mainwindow.cpp:252` `buildWorkspace()` — CONTROL STRIP（左油墨立邊）、7:5 heavy cards、Ledger timeline
- `src/subtitleeditor.cpp:43` — 工具列 `microBtn` mono 全大寫，表頭改 `№ / IN — / OUT — / TEXT / TRANSLATION`
- `src/waveformwidget.cpp:337` — 軌塊由綠改「紙白／油墨／粉高光」ledger，handle 以油墨直條

## 交互與動效

- **時序：** 150–300ms `easeOut`，`prefers-reduced-motion` 保留
- **聚焦：** 1.5px ink 實線（輸入框 `border: 1.5px solid text`），不以顏色唯一傳意
- **觸控：** 最小 44×44pt，髮絲按鈕亦以 hitSlop 保證
- **反饋：** 進度條 4px 髮絲軌＋粉填充；播放頭 `danger`→粉一致；緊貼翻譯 Strip 仍保持 `update()` 節流

## 對照原版

| 原版 (CapCut-style) | Editorial (Paper) |
|---|---|
| 圓角 6–10px、藍主色 `#4C88FF`、柔和陰影 | 直角 0、粉 `#EC4899` 單點綴、無陰影僅髮絲線 |
| TopBar 48px emoji 導航 | Masthead 三層：heavy+wordmark+index row，mono 7pt 全大寫 |
| 64px NavRail emoji 按鈕 | 78px 書脊索引 01/02 數字＋髮絲線 |
| Cards `border-radius:10px` | `#cardHeavy` 頂 2.5px 油墨線、`border-radius:0` |
| 綠色時間軸軌塊 | 紙白／油墨／粉 ledger |

## 建置驗證

```powershell
cmake -B build -S . -DCMAKE_PREFIX_PATH="C:\Qt\6.11.0\msvc2022_64"
cmake --build build --config Release --parallel
build\Release\YumuStudio.exe         # 需 windeployqt 或 Qt bin in PATH
```

## 未來可延伸

- 字體打包：以 `QFontDatabase::addApplicationFont` 內嵌 Libre Bodoni/Public Sans/JetBrains Mono，避免依賴系統安裝
- 紙紋：`panelBg`疊 3% 紙紋噪點（`background-image: radial-gradient` 透過 QSS `border-image` 或 painter）
- Pull-quote：選中字幕以襯線大引號＋左粉立邊強化「手稿」語彙
- Drop-cap：Manuscript 首條首字放大 4em 細節
