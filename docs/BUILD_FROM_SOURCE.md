# Yumu Studio 從源代碼建構說明書

本文件說明如何在 Windows 上由源代碼建構 Yumu Studio。建構只需要 Qt 6、Visual Studio 2022 及 CMake；轉寫引擎與模型在程式內按需下載。

---

## 一、系統需求

| 項目 | 要求 |
|---|---|
| 作業系統 | Windows 10 / 11（64 位元） |
| 編譯器 | Visual Studio 2022，需勾選「使用 C++ 的桌面開發」工作負載 |
| Qt | Qt 6.7–6.11 開源版，MSVC 2022 64-bit |
| CMake | 3.20 或以上 |
| FFmpeg | 僅執行期需要；用於抽取音訊及匯出影片 |

不需要預先安裝 whisper.cpp、Python、CUDA Toolkit 或 Vulkan SDK。程式會在「模型」頁下載官方 transcribe.cpp native package（CPU＋Vulkan 或 CUDA）及所需的 GGUF 模型。

### Qt 元件

Qt Online Installer 需要：

- Core、Gui、Widgets
- Network、Sql（SQLite driver）
- Multimedia、MultimediaWidgets
- LinguistTools（`lrelease`，建構翻譯資源）
- Test（只在建置測試時使用）

---

## 二、取得源代碼

```powershell
git clone <本倉庫網址> YumuStudio
cd YumuStudio
```

---

## 三、建構

### 一鍵腳本（推薦）

```powershell
powershell -ExecutionPolicy Bypass -File scripts\rebuild_all.ps1
```

常用參數：

| 參數 | 說明 |
|---|---|
| `-QtPath "C:\Qt\6.11.0\msvc2022_64"` | 手動指定 Qt 路徑 |
| `-Clean` | 先刪除 build 目錄 |
| `-Launch` | 建置成功後立即啟動 |

### 手動 CMake

```powershell
cmake -B build -S . -DCMAKE_PREFIX_PATH="C:\Qt\6.11.0\msvc2022_64"
cmake --build build --config Release --parallel
```

輸出：

```text
build\Release\YumuStudio.exe
build\Release\yumu-transcribe.exe
```

`yumu-transcribe.exe` 是 app 與官方 transcribe.cpp C API 之間的程序隔離橋樑。它必須與 `YumuStudio.exe` 放在同一資料夾（或 `bin\`），但不需要與 app 靜態連結。

### 建置及執行測試

```powershell
ctest --test-dir build -C Release --output-on-failure
```

測試使用 Qt 的 `offscreen` platform，不需要顯示器。網絡模型下載及真實轉寫不會在一般 `ctest` 中執行。

---

## 四、直接執行 build 輸出

`build\Release\YumuStudio.exe` 需要 Qt DLL。任選一種：

1. 把 `C:\Qt\6.11.0\msvc2022_64\bin` 加入 `PATH`；
2. 執行 `windeployqt build\Release\YumuStudio.exe`；或
3. 使用 `docs/MAKE_PORTABLE.md` 製作便攜版。

---

## 五、FFmpeg（執行期）

程式依序尋找：

1. 便攜包內的 `bin\ffmpeg.exe`；
2. 設定中指定的 FFmpeg 路徑；
3. 系統 `PATH` 中的 `ffmpeg`。

---

## 六、首次啟動

1. 開啟左側「模型」頁。
2. 安裝 `transcribe.cpp · CPU + Vulkan`（任何電腦可用），NVIDIA 用戶亦可安裝 CUDA 版本。
3. 搜尋或篩選模型，選擇量化版本並下載。預設建議 `Whisper large-v3-turbo Q8_0`；中文／廣東話亦可選 Fun-ASR-Nano。
4. 回到「工作室」，開啟影片，選擇語言，按「轉寫」。

模型下載前會由 Hugging Face metadata 解析 SHA-256，下載後強制驗證。舊版 `.bin`、ONNX、PyTorch 模型不會被刪除，但新版不再載入它們；請下載對應的 GGUF 版本。

---

## 七、常見問題

| 問題 | 解決方法 |
|---|---|
| `Could not find a package configuration file provided by "Qt6"` | `-DCMAKE_PREFIX_PATH` 未指向 Qt 的 MSVC 目錄 |
| 找不到 `Qt6Sql` 或 `QSQLITE driver not loaded` | 安裝 Qt Sql 元件，並確認 `plugins\sqldrivers\qsqlite.dll` 已部署 |
| `lrelease` 找不到 | 安裝 Qt LinguistTools 元件 |
| 建置成功但啟動即閃退 | 用 `windeployqt` 部署 Qt DLL，不要只複製 exe |
| 轉寫提示找不到 runtime | 到「模型」頁安裝 transcribe.cpp runtime，並確認 `yumu-transcribe.exe` 與 app 同目錄 |
| 模型下載失敗 | 確認網絡可連 Hugging Face，並重試；沒有可信 SHA-256 的檔案會被拒絕 |

---

## 版本號管理

專案根目錄的 `VERSION`（MAJOR.MINOR.PATCH）是唯一權威版本來源。`scripts/rebuild_all.ps1` 與 `scripts/make_portable.bat` 在正式建置前會自動遞增 patch 版號，並同步 Inno Setup／README／打包文件；`scripts/bump_version.ps1` 可單獨執行。若要沿用現有版本號（例如 CI 重複建置），對 rebuild_all.ps1 使用 `-NoVersionBump`，對 make_portable.bat 設 `YUMU_SKIP_VERSION_BUMP=1`。CMake 會讀取 `VERSION` 作為 `project()` 版本、`APP_VERSION` 與 Windows 版本資源（`src/version.rc.in`）的來源，請勿在其他地方硬編碼版本號。