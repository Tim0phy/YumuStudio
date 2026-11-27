# Yumu Studio 便攜版製作說明書

本文件說明如何把建置完成的 Yumu Studio 打包成免安裝的 Portable ZIP。

---

## 一、打包腳本會做什麼

`scripts\make_portable.bat` 會：

1. 清空並重建 `YumuStudio_Portable\`；
2. 複製 `YumuStudio.exe` 及 `yumu-transcribe.exe`；
3. 執行 `windeployqt`，部署 Qt、Multimedia、Network、Sql 及 SQLite driver；
4. 複製 `ffmpeg.exe` 到 `bin\`；
5. 產生 `portable.flag`、`Launch.bat` 及 `README.txt`；
6. 檢查關鍵檔案是否齊全。

轉寫引擎與模型不預先打包。用戶第一次使用時在程式內下載。

## 二、前置條件

| 項目 | 說明 |
|---|---|
| 已完成建置 | `build\Release\YumuStudio.exe` 及 `yumu-transcribe.exe` 存在 |
| Qt | Qt 6.7–6.11 MSVC 版，包含 `windeployqt.exe` |
| FFmpeg | 專案根目錄的 `bin\ffmpeg.exe`，或系統 PATH 中的 ffmpeg |

## 三、執行打包

```bat
cd /d <專案根目錄>
scripts\make_portable.bat
```

Qt 不在標準位置時：

```bat
set QT_ROOT=C:\Qt\6.11.0\msvc2022_64
scripts\make_portable.bat
```

## 四、產出結構

```text
YumuStudio_Portable\
├─ YumuStudio.exe
├─ yumu-transcribe.exe      transcribe.cpp C API bridge
├─ Launch.bat
├─ portable.flag
├─ README.txt
├─ bin\ffmpeg.exe
├─ config\
│   ├─ settings.ini
│   └─ glossary.json
├─ engines\
│   └─ transcribe.cpp\standard|cuda\
├─ models\
└─（Qt DLL、platforms、multimedia、sqldrivers 等）
```

`engines\` 與 `models\` 初次打包時是空資料夾。引擎與模型在用戶電腦上下載，因此 ZIP 只包含 app 本身。

## 五、發佈

### ZIP

1. 壓縮整個 `YumuStudio_Portable\`；
2. 用戶解壓到可寫入資料夾；
3. 雙擊 `Launch.bat` 或 `YumuStudio.exe`。

### Installer EXE

```bat
scripts\make_installer.bat
```

會先建立 Portable 內容，再用 Inno Setup 編譯。輸出位於 `Releases\`。

## 六、可攜模式

`portable.flag` 存在時：

| 資料 | 位置 |
|---|---|
| 設定 | `config\settings.ini` |
| 詞庫 | `config\glossary.json` |
| 引擎 | `engines\transcribe.cpp\` |
| 模型 | `models\transcribe.cpp\` |
| 目錄 cache | `engines\catalog\` |

沒有 `portable.flag` 時使用 `%APPDATA%` / `%LOCALAPPDATA%`。

## 七、注意事項

- 發佈前清空 `config\` 內的個人絕對路徑。
- 不要把已下載的 `engines\`、`models\` 直接塞進發佈 ZIP，除非你接受巨大的檔案及授權／更新管理責任。
- 確認 `sqldrivers\qsqlite.dll` 已由 `windeployqt` 部署，否則模型目錄無法載入。
- CUDA runtime 套件約 250 MB；CPU＋Vulkan 套件約 18 MB。
