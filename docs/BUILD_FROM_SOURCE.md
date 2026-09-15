# Yumu Studio 從源代碼建構說明書

本文件說明如何在 Windows 上由源代碼建構 Yumu Studio（`YumuStudio.exe`）。
所有步驟同樣適用於一般用户與開發者；建構完成後如需製作免安裝的便攜版，
請參閱 [MAKE_PORTABLE.md](MAKE_PORTABLE.md)。

---

## 一、系統需求

| 項目 | 要求 |
|---|---|
| 作業系統 | Windows 10 / 11（64 位元） |
| 編譯器 | Visual Studio 2022，需勾選「**使用 C++ 的桌面開發**」工作負載（MSVC v143） |
| Qt | Qt 6.7 – 6.11 開源版，選擇 **MSVC 2022 64-bit** 元件 |
| CMake | 3.20 或以上（Visual Studio 2022 已內置，亦可獨立安裝） |
| Git | 建議安裝（用於取得源代碼），非必需 |
| FFmpeg | 僅**執行期**需要（見第五節），建構不需要 |

> **重要：不需要預先準備 whisper.cpp、CUDA Toolkit 或模型檔案。**
> 六個轉寫引擎（whisper.cpp、faster-whisper、FunASR、Qwen3-ASR、FireRedASR、
> Parakeet）與所有 AI 模型均由程式內建的「設定 → 音訊轉寫引擎」頁面於
> **執行時自動下載或在本機編譯**。Vulkan SDK 亦只在用戶想讓程式替自己
> 自動編譯 Vulkan 版 whisper.cpp 時才需要。

### 安裝 Qt 的注意事項

使用 [Qt Online Installer](https://www.qt.io/download-open-source) 時：

1. 選擇任一 Qt 6.7 至 6.11 版本；
2. 勾選 **MSVC 2022 64-bit**；
3. 保持預設元件即可（程式需要 Core、Gui、Widgets、Network、Multimedia、
   MultimediaWidgets，全部屬於預設安裝）。

以下說明假設 Qt 安裝在 `C:\Qt\6.11.0\msvc2022_64`。如版本不同，
請把指令中的路徑換成自己的安裝位置。

---

## 二、取得源代碼

```powershell
git clone <本倉庫網址> YumuStudio
cd YumuStudio
```

或直接在 GitHub 下載 ZIP 並解壓。

---

## 三、建構

### 方法 A：一鍵腳本（最簡單）

```powershell
cd <專案根目錄>
powershell -ExecutionPolicy Bypass -File scripts\rebuild_all.ps1
```

腳本會自動偵測 `C:\Qt` 下的 Qt 6.7–6.11 MSVC 安裝、增量構建，
完成後顯示 `build\Release\YumuStudio.exe` 位置。
常用參數：

| 參數 | 說明 |
|---|---|
| `-QtPath "C:\Qt\6.11.0\msvc2022_64"` | 手動指定 Qt 路徑 |
| `-Clean` | 先刪除 build 目錄完整重建 |
| `-Launch` | 構建成功後立即啟動 |
| `-BuildinWhisper` | （進階）另外編譯 whisper.cpp 並靜態連結進主程式；啟用 Vulkan 時需要 Vulkan SDK |

### 方法 B：手動 CMake

在源代碼根目錄（有 `CMakeLists.txt` 的那一層）執行：

```powershell
cmake -B build -S . -DCMAKE_PREFIX_PATH="C:\Qt\6.11.0\msvc2022_64"
cmake --build build --config Release --parallel
```

完成後可執行檔位於：

```
build\Release\YumuStudio.exe
```

### 使用 Visual Studio 圖形介面（替代方法）

```powershell
cmake -B build -S . -G "Visual Studio 17 2022" -DCMAKE_PREFIX_PATH="C:\Qt\6.11.0\msvc2022_64"
```

然後開啟 `build\YumuStudio.sln`，選取 **Release | x64** 並建置 `YumuStudio` 專案。

### 可用的 CMake 開關

| 參數 | 預設 | 說明 |
|---|---|---|
| `-DCMAKE_PREFIX_PATH=...` | （必填） | Qt 6 MSVC 安裝路徑 |
| `-DYUMU_BUILD_SELFTEST=ON` | OFF | 額外編譯開發者自測工具 `yumu_selftest.exe`（下載管線／斷句／磁吸對齊／詞庫測試），一般用户無需開啟 |
| `-DYUMU_ENABLE_VULKAN=OFF` | ON | 僅在使用內置 whisper.cpp 靜態連結時有意義，一般建置不用理會 |

---

## 四、直接執行 build 輸出

`build\Release\YumuStudio.exe` 需要能找到 Qt 的 DLL，三種方式任擇其一：

1. 把 `C:\Qt\6.11.0\msvc2022_64\bin` 加入 PATH 後再啟動；或
2. 執行一次 `windeployqt build\Release\YumuStudio.exe`，之後該資料夾即可獨立執行；或
3. 直接按 [MAKE_PORTABLE.md](MAKE_PORTABLE.md) 製作完整便攜版（推薦）。

## 五、FFmpeg（執行期）

轉寫前需要抽取音訊，程式會依下列順序尋找 `ffmpeg.exe`：

1. Portable 包內的 `bin\ffmpeg.exe`；
2. 設定中手動指定的路徑（設定 → 一般設定 → 轉寫進階 → FFmpeg 路徑）；
3. 系統 PATH 中的 `ffmpeg`。

最簡單的做法是下載 FFmpeg Windows 組建後，將 `ffmpeg.exe`
放到便攜包的 `bin\` 資料夾（見便攜版說明書）。

---

## 六、首次啟動流程

1. 啟動後程式只會在**第一次**自動開啟設定頁，引導進行硬體偵測；
   之後每次啟動不會再打斷操作。
2. 到「音訊轉寫引擎」頁面選擇引擎及 CPU / CUDA / Vulkan 變體並按下「安裝」：
   - whisper.cpp 有官方預編譯包時直接下載解壓；
   - 官方沒有 Vulkan 預編譯包時，若偵測到 CMake + MSVC + Vulkan SDK 會自動本機編譯；
   - Python 引擎會自動部署一份私有 Python 3.12 環境，不影響系統 Python。
3. 在同一頁面下載所需模型。
4. 選好影片即可按「轉寫」（Ctrl+G）。

---

## 七、常見問題

| 問題 | 解決方法 |
|---|---|
| `Could not find a package configuration file provided by "Qt6"` | `-DCMAKE_PREFIX_PATH` 未指向 Qt 的 MSVC 目錄（應包含 `lib\cmake\Qt6`） |
| 找不到 `Qt6Multimedia` | Qt 安裝時未包含 Multimedia 元件，用 Qt Maintenance Tool 補裝 |
| 連結錯誤 LNK1168 / 無法覆寫 YumuStudio.exe | 先關閉正在執行的 YumuStudio.exe 再重建 |
| 建置成功但啟動即閃退 | 以 windeployqt 部署 DLL（見第四節），不要只複製 exe |
| 轉寫時提示找不到 whisper.cpp 後端 | 到「設定 → 音訊轉寫引擎」安裝後端，或在進階設定手動指定 whisper-cli.exe |

---

## 八、開發者自測（可選）

```powershell
cmake -B build -S . -DCMAKE_PREFIX_PATH="C:\Qt\6.11.0\msvc2022_64" -DYUMU_BUILD_SELFTEST=ON
cmake --build build --config Release --target yumu_selftest
build\Release\yumu_selftest.exe install whisper.cpp cpu   # 測試引擎下載
build\Release\yumu_selftest.exe model whisper.cpp tiny    # 測試模型下載
build\Release\yumu_selftest.exe tools                     # 斷句/磁吸/詞庫單元測試
build\Release\yumu_selftest.exe list                      # 列出沙盒已安裝項目
```

所有測試產物都隔離在 `build\Release\sandbox\`，不會影響正式設定。
