# Yumu Studio

> Windows 原生字幕工作站 · Qt 6 · 本地 AI 轉寫 → 字幕編輯 → 影片匯出

Yumu Studio 以單一 **transcribe.cpp** 引擎支援 Whisper、Parakeet、Qwen3-ASR、Fun-ASR-Nano 等多個 GGUF 模型家族。語音、模型及字幕留在本機；只有你主動設定的翻譯或 AI 校正才會使用網絡。

## 主要功能

- **一個引擎，多個模型家族**：官方 transcribe.cpp runtime，支援 CPU、Vulkan、NVIDIA CUDA；模型目錄直接讀取官方 `catalog.db`。
- **GGUF 模型管理**：下載前由 Hugging Face metadata 取得 SHA-256，下載後強制驗證；亦可匯入自訂 `.gguf`。
- **字幕時間戳**：原生 timestamp 模型直接使用 ASR segment；不提供 timestamp 的模型會先做語音分段，再把字幕映射回原片時間。
- **字幕編輯**：SRT／VTT／TXT 匯入匯出、undo／redo、搜尋取代、時間平移、智慧斷句、場景切點對齊。
- **AI 翻譯及校正**：OpenAI、Anthropic、Ollama、Gemini。
- **預覽及時間軸**：GPU／CPU 解碼、波形時間軸、磁吸、縮放、字幕位置拖曳、安全框。
- **樣式工坊**：6 組預設、字體、描邊、陰影、九宮格及自由位置。
- **匯出**：SRT／VTT／TXT、MP4 字幕燒錄、ProRes 4444 透明字幕 MOV。
- **Apple 風格界面**：原生 Qt Widgets、淺色／深色、單一藍色 accent、可中斷淡入轉場、鍵盤 focus；無 WebEngine。設計方向見 [`docs/APPLE_DESIGN.md`](docs/APPLE_DESIGN.md)。
- **便攜模式**：`portable.flag` 存在時，設定、引擎及模型全部保存在程式資料夾。

## 系統需求

| 項目 | 最低 | 推薦 |
|---|---|---|
| OS | Windows 10/11 64-bit | Windows 10/11 64-bit |
| CPU | x86-64 4 核心 | 8 核心以上 |
| RAM | 4 GB | 8 GB+ |
| GPU | 無（CPU／Vulkan） | NVIDIA CUDA 12 |
| 磁碟 | 1 GB + 模型 | 5 GB+ |

## 首次使用

1. 啟動程式，開啟左側 **Models**。
2. 安裝 `transcribe.cpp · CPU + Vulkan`；NVIDIA 用戶可另裝 CUDA 版本。
3. 選擇模型及量化版本。預設建議 `Whisper large-v3-turbo Q8_0`；中文／廣東話可選 Fun-ASR-Nano。
4. 回 **Workspace**，開啟影片，選擇語言，按 **Transcribe**。

> 舊版 `.bin`、ONNX、PyTorch 模型不會被刪除，但新版不再載入；請下載對應 GGUF。FireRedASR、Paraformer 等未有 transcribe.cpp GGUF 支援的模型已退出目錄。

## 常用快捷鍵

| 動作 | 快捷鍵 |
|---|---|
| 開啟影片 | `Ctrl+O` |
| 儲存 SRT | `Ctrl+S` |
| 轉寫 | `Ctrl+G` |
| 翻譯 | `Ctrl+T` |
| 匯出 | `Ctrl+E` |
| 進階匯出 | `Ctrl+Shift+E` |
| 翻譯預覽 | `Ctrl+Shift+T` |
| 字幕時間微調 | `Alt+← / Alt+→`（加 `Shift` 為 ±10ms） |
| 刪除字幕 | `Delete` |
| 搜尋／取代 | `Ctrl+F` / `Ctrl+H` |
| 復原／重做 | `Ctrl+Z` / `Ctrl+Shift+Z` |

## 從源碼建置

需要 Qt 6.7–6.11 MSVC 2022 64-bit、Visual Studio 2022 及 CMake 3.20+。無需預裝 whisper.cpp、Python、CUDA Toolkit 或 Vulkan SDK。

```powershell
powershell -ExecutionPolicy Bypass -File scripts\rebuild_all.ps1
# 或
cmake -B build -S . -DCMAKE_PREFIX_PATH="C:\Qt\6.11.0\msvc2022_64"
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

輸出：

- `build\Release\YumuStudio.exe`
- `build\Release\yumu-transcribe.exe`

詳見 [`docs/BUILD_FROM_SOURCE.md`](docs/BUILD_FROM_SOURCE.md)、[`docs/MAKE_PORTABLE.md`](docs/MAKE_PORTABLE.md)。

## 安全設計

- FFmpeg 輸入、暫存目錄及 prompt 經 `SecurityPolicy` 驗證。
- 引擎及模型下載使用 HTTPS host allowlist、redirect 驗證及 SHA-256；沒有可信 digest 的執行檔或模型會被拒絕。
- 轉寫在獨立 `yumu-transcribe.exe` 程序執行，GPU／模型崩潰不會帶走主程式。
- API Key 以 Windows DPAPI 加密。
- 網絡請求遵守 app proxy 設定。

## 授權

GPL-3.0。第三方組件：

- [transcribe.cpp](https://github.com/handy-computer/transcribe.cpp) — MIT
- [FFmpeg](https://ffmpeg.org/) — LGPL v2.1+
- [Qt](https://www.qt.io/) — LGPL / commercial

FFmpeg 以動態方式使用；源碼及二進位可從 https://ffmpeg.org 取得。
