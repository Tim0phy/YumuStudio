<div align="center">
  <img src="icon.png" alt="Yumu Studio" width="84" />
  <h1>Yumu Studio</h1>
  <p><strong>原生 AI 字幕工作站 · Windows / macOS (Apple Silicon) · 本地轉寫 → 字幕編輯 → 影片匯出</strong></p>
  <p>
    <img src="https://img.shields.io/badge/Version-2.0.3-0071E3" alt="Version 2.0.3" />
    <img src="https://img.shields.io/badge/Qt-6.7--6.11-41CD52?logo=qt&logoColor=white" alt="Qt 6.7-6.11" />
    <img src="https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white" alt="C++17" />
    <img src="https://img.shields.io/badge/CMake-3.20%2B-064F8C?logo=cmake&logoColor=white" alt="CMake 3.20+" />
    <img src="https://img.shields.io/badge/transcribe.cpp-v0.5.1-6E40C9" alt="transcribe.cpp v0.5.1" />
    <img src="https://img.shields.io/badge/Platform-Windows%20%7C%20macOS%20arm64-0078D6" alt="Platform Windows | macOS arm64" />
    <a href="LICENSE.txt"><img src="https://img.shields.io/badge/License-GPL--3.0-blue" alt="License: GPL-3.0" /></a>
  </p>
</div>

Yumu Studio 是專為 Windows 與 macOS（Apple Silicon）打造的原生桌面字幕工作站，以單一 **transcribe.cpp** 引擎支援 Whisper、Parakeet、Qwen3-ASR、Fun-ASR-Nano 等多個 GGUF 模型家族。語音、模型與字幕全程留在本機；僅在主動使用 AI 翻譯、AI 校正或檢查應用程式更新時才會連線。
<img width="901" height="581" alt="image" src="https://github.com/user-attachments/assets/bfc92da9-fa12-4503-b585-494d4a52d04f" />

## v2.0.3 Release Notes

- **macOS Apple Silicon (ARM64) 原生支援**：新增 `YumuStudio.app` Bundle 建置與獨立 `yumu-transcribe` 轉寫程序，支援 macOS 13.0+（ARM64）。
- **Apple Metal ASR 加速**：支援 `transcribe.cpp` v0.5.1 Apple Metal 後端（可內建於 `Contents/Frameworks/transcribe/` 或於 Models 頁面下載 `macos-arm64-metal` 套件，並於需要時自動回退至 CPU）。
- **VideoToolbox 硬體解碼與匯出**：macOS 媒體預覽啟用 `videotoolbox` 硬體解碼，影片匯出支援 `h264_videotoolbox` / `hevc_videotoolbox`。
- **macOS 系統原生整合**：支援 macOS Keychain API Key 加密（`keychain:`）、轉寫與匯出期間防休眠（`IOPMAssertion`）、系統 Reduce Motion 偏好偵測、`sysctlbyname` 硬體偵測及 Apple 系統字體回退（`-apple-system` / `PingFang TC` / `SF Pro Text`）。
- **macOS 更新與自動化打包 CI**：更新檢查器支援匹配 `.dmg` / `macos-arm64` 發行資產；新增 `.github/workflows/build-macos-arm64.yml`，於 `macos-15` runner 自動編譯、執行 `ctest`、打包內建 `transcribe.cpp` 與靜態 `ffmpeg` 的 `.dmg` 及 `.sha256`。

## 主要功能

- **單一引擎與 GGUF 模型生態**：採用官方 `transcribe.cpp` runtime（支援 CPU、Vulkan、NVIDIA CUDA、Apple Metal），模型目錄直接讀取內建官方 `catalog.db`。下載前先從 Hugging Face metadata 取得 SHA-256，下載後強制驗證，亦支援匯入自訂 `.gguf`。
- **精準字幕時間戳**：原生 timestamp 模型直接使用 ASR segment；未提供 timestamp 的模型會先進行語音分段，再將字幕精確映射回原片時間。
- **原畫質預覽與高效時間軸**：
  - 預覽一律以來源解析度與原始幀率播放，於工具列與設定頁提供 **CPU / GPU 解碼**即時切換，並透過半透明疊層合成字幕與安全框。
  - 進度條顯示字幕時間刻度、拖曳採用幀步調節流（scrub coalescing），搭配波形與疊層快取渲染，大型字幕檔仍能流暢操作。
  - 支援波形時間軸拖曳、磁吸對齊、縮放、畫面內字幕位置拖曳及各平台安全框。
- **完整字幕編輯與學習迴圈**：支援 SRT／VTT／TXT 匯入匯出、多步復原／重做、搜尋取代、時間平移、智慧斷句、場景切點對齊，並可從手動修訂自動學習詞彙至詞彙表與 ASR 提示詞。
- **AI 翻譯與校正**：整合 OpenAI、Anthropic、Ollama、Gemini，支援翻譯預覽與逐句校正。
- **樣式工坊與匯出**：內建 6 組預設與自訂樣式庫（視覺化卡片預覽）、字體、描邊、陰影、九宮格及自由定位；可匯出 SRT／VTT／TXT、MP4 字幕燒錄及 ProRes 4444 透明字幕 MOV。
- **應用內自動更新**：支援從 GitHub Releases 檢查並下載更新（強制 SHA-256 校驗）；Windows 安裝版直接啟動安裝程式、便攜版透過獨立更新器就地替換並保留 `config/`、`engines/`、`models/`，macOS 則下載 `.dmg` 發行包。
- **原生 Apple 風格界面與便攜模式**：純原生 Qt Widgets（無 WebEngine），支援淺色／深色主題、可中斷轉場動畫與防誤觸滾輪保護（WheelGuard）；Windows 存在 `portable.flag` 時所有資料皆保存於程式資料夾，並內建打包 MSVC++ runtime。

## 系統需求

| 項目 | Windows | macOS (Apple Silicon) |
|---|---|---|
| 作業系統 | Windows 10 / 11 64-bit | macOS 13.0 (Ventura) 或以上 |
| 處理器 | x86-64 4 核心（推薦 8 核心以上） | Apple Silicon (M1 / M2 / M3 / M4) |
| 記憶體 | 4 GB（推薦 8 GB 以上） | 8 GB 或以上（統一記憶體） |
| GPU 加速 | CPU / Vulkan / NVIDIA CUDA 12 | Apple Metal（自動支援 CPU 回退） |
| 磁碟空間 | 1 GB + 模型空間（推薦 5 GB 以上） | 1 GB + 模型空間（推薦 5 GB 以上） |

## 快速開始

1. 啟動 Yumu Studio，開啟左側 **Models** 頁面。
2. 安裝對應平台的 `transcribe.cpp` runtime（Windows 可選 `CPU + Vulkan` 或 `NVIDIA CUDA`；macOS `.dmg` 已內建 Apple Metal runtime，亦可在 Models 頁面管理 `Apple Metal`）。
3. 選擇模型與量化版本（預設推薦 `Whisper large-v3-turbo Q8_0`；中文／廣東話可選 `Fun-ASR-Nano`）。
4. 切換回 **Workspace**，開啟影片、選擇語言後按下 **Transcribe**。

> [!NOTE]
> 舊版 `.bin`、ONNX 與 PyTorch 模型不會被刪除，但新版不再載入，請改下載對應的 GGUF 模型。未有 `transcribe.cpp` GGUF 支援的模型（如 FireRedASR、Paraformer）已退出目錄。

## 常用快捷鍵

> macOS 請將 `Ctrl` 替換為 `⌘`。

| 動作 | 快捷鍵 |
|---|---|
| 開啟影片 | `Ctrl+O` |
| 儲存 SRT | `Ctrl+S` |
| 開始轉寫 | `Ctrl+G` |
| AI 翻譯 | `Ctrl+T` |
| 翻譯預覽 | `Ctrl+Shift+T` |
| 匯出 | `Ctrl+E` |
| 進階匯出 | `Ctrl+Shift+E` |
| 字幕時間微調 | `Alt+←` / `Alt+→`（加 `Shift` 為 ±10ms） |
| 刪除字幕 | `Delete` |
| 搜尋／取代 | `Ctrl+F` / `Ctrl+H` |
| 復原／重做 | `Ctrl+Z` / `Ctrl+Shift+Z` |

## 從源碼建置

需要 **Qt 6.7–6.11** 與 **CMake 3.20+**。無需預裝 whisper.cpp、Python、CUDA Toolkit 或 Vulkan SDK。

### Windows（MSVC 2022 64-bit，不支援 MinGW）

```powershell
powershell -ExecutionPolicy Bypass -File scripts\rebuild_all.ps1
```

或手動建置並執行測試：

```powershell
cmake -B build -S . -DCMAKE_PREFIX_PATH="C:\Qt\6.11.0\msvc2022_64"
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

建置輸出（位於 `build\Release\`）：`YumuStudio.exe`（主應用程式）、`yumu-transcribe.exe`（獨立轉寫程序）、`yumu-updater.exe`（便攜版更新程序）。

### macOS（Apple Silicon）

```bash
cmake -B build -S . \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="/path/to/Qt/6.8.3/macos" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
  -DBUILD_TESTING=ON
cmake --build build --parallel "$(sysctl -n hw.ncpu)"
ctest --test-dir build --output-on-failure
```

建置輸出：`build/YumuStudio.app`（內含 `Contents/MacOS/yumu-transcribe`）。

> [!TIP]
> 完整建置與打包說明請參閱 [`docs/BUILD_FROM_SOURCE.md`](docs/BUILD_FROM_SOURCE.md)、[`docs/MAKE_PORTABLE.md`](docs/MAKE_PORTABLE.md) 與 [`docs/APPLE_DESIGN.md`](docs/APPLE_DESIGN.md)。

## 安全設計

- **子程序邊界驗證**：所有 FFmpeg 輸入路徑、暫存目錄與 prompt 皆經過 `SecurityPolicy` 檢查（含 macOS `/var` 符號連結標準化驗證）。
- **下載完整性保護**：引擎、模型與應用程式更新皆強制使用 HTTPS host allowlist、redirect 驗證與 SHA-256 校驗；缺少可信 digest 的檔案會被拒絕。
- **程序隔離**：ASR 轉寫於獨立的 `yumu-transcribe`（Windows 為 `yumu-transcribe.exe`）中執行，模型或 GPU 異常不會影響主程式穩定性。
- **本機憑證加密**：API Key 使用 Windows DPAPI 或 macOS Keychain 加密儲存，所有網絡請求皆遵守應用程式代理設定。

## 授權與第三方組件

本專案採 [GPL-3.0](LICENSE.txt) 授權。完整第三方授權聲明與版權告示請參閱 [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)：

- [transcribe.cpp](https://github.com/handy-computer/transcribe.cpp) — MIT License
- [FFmpeg](https://ffmpeg.org/) — LGPL v2.1+（以外部程序動態呼叫；源碼與二進位檔可從 https://ffmpeg.org 取得）
- [Qt 6](https://www.qt.io/) — LGPL v3 / Commercial（動態連結）
