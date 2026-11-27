# Yumu Studio 便攜版製作說明書

本文件說明如何把建置完成的 `YumuStudio.exe` 打包成**免安裝便攜版**
（Portable），可以直接壓縮成 ZIP 發佈，用户解壓後雙擊即用。
建構 exe 的方法請先參閱 [BUILD_FROM_SOURCE.md](BUILD_FROM_SOURCE.md)。

---

## 一、打包腳本會做什麼

`scripts\make_portable.bat` 會自動：

1. 清空並重建 `YumuStudio_Portable\` 資料夾；
2. 複製 `build\Release\YumuStudio.exe`；
3. 執行 `windeployqt --release --multimedia --network ...`
   自動部署所有需要的 Qt DLL 與外掛（platforms、multimedia、tls 等）;
4. 複製 `ffmpeg.exe` 到 `bin\`；
5. 有安裝 Vulkan SDK 時複製 `vulkan-1.dll`（供開發／診斷；transcribe.cpp runtime 使用 GPU 驅動提供的 Vulkan loader）；
6. 複製 `scripts\local_asr_runner.py` 及 `requirements-local-asr.txt`；
7. 產生 `portable.flag`（令程式進入可攜模式）、`Launch.bat` 與 `README.txt`；
8. 最後檢查關鍵檔案是否齊全。

## 二、前置條件

| 項目 | 說明 |
|---|---|
| 已完成建置 | `build\Release\YumuStudio.exe` 存在 |
| Qt | 安裝了 Qt 6.7–6.11 MSVC 版（需要其中的 `windeployqt.exe`） |
| FFmpeg | 把 `ffmpeg.exe` 放在專案根目錄的 `bin\ffmpeg.exe`，或確保它在系統 PATH 中 |
| Vulkan SDK（可選） | 已設定 `VULKAN_SDK` 環境變數時才會附帶 `vulkan-1.dll` |

## 三、執行打包

```bat
cd /d <專案根目錄>
scripts\make_portable.bat
```

打包前會自動呼叫 `scripts/rebuild_all.ps1`，把 `VERSION` 的 patch 版號 +1
並重新建置，確保 EXE、portable README 與安裝檔版本一致。
如要沿用目前已建置版本而不遞增、不重建，可先設定
`set YUMU_SKIP_VERSION_BUMP=1` 再執行打包腳本。

Qt 不在標準安裝位置時，先指定再執行：

```bat
set QT_ROOT=C:\Qt\6.11.0\msvc2022_64
scripts\make_portable.bat
```

看到 `[OK] Portable package created: ...` 即代表成功，
輸出資料夾為專案根目錄下的 `YumuStudio_Portable\`。

## 四、產出結構

```
YumuStudio_Portable\
├─ YumuStudio.exe          主程式
├─ Launch.bat              啟動器（雙擊這個也可以）
├─ portable.flag           可攜模式標記（不可刪除）
├─ README.txt
├─ local_asr_runner.py     本地 ASR runner（transcribe.cpp 專用）
├─ bin\ffmpeg.exe          音訊抽取／影片匯出用
├─ config\                 設定資料夾
│   ├─ settings.ini        （首次啟動自動生成，出廠值全部留空）
│   └─ glossary.json       專屬詞庫（使用「工具 → 專屬詞庫」後生成）
├─ engines\                執行時下載的轉寫引擎
│   ├─ transcribe.cpp\auto\ 安裝 manifest
│   └─ python\             私有 Python 與 transcribe.cpp wheels
├─ models\                 執行時下載的模型
└─ （Qt DLL 與 plugins…）
```

> `engines\` 與 `models\` 初次打包時是空資料夾——引擎和模型由用户
> 在自己電腦上首次使用時按需下載，因此 ZIP 體積只有幾十 MB。

## 五、發佈給用户

### 方法一：免安裝 ZIP（推薦一般用戶）

1. 將整個 `YumuStudio_Portable\` 資料夾壓縮成 ZIP（例如 `YumuStudio-Portable-win64.zip`）；
2. 用户解壓到任何可寫入的資料夾（建議不要放在 `C:\Program Files`）；
3. 雙擊 `Launch.bat` 或 `YumuStudio.exe` 即可使用。

### 方法二：Installer EXE（Inno Setup）

如果想提供傳統的安裝程式（`.exe` installer）：

1. 先安裝 [Inno Setup 6](https://jrsoftware.org/isinfo.php)；
2. 執行：
   ```bat
   scripts\make_installer.bat
   ```
   這會先跑 `make_portable.bat`（含一次版本遞增與重新建置），再用 Inno Setup 編譯 `scripts\YumuStudio.iss`；
3. 輸出位於 `Releases\YumuStudio-2.0.1-Setup.exe`；
4. 用戶下載後雙擊安裝，可選桌面捷徑，安裝完畢後從開始功能表啟動。

> `scripts\YumuStudio.iss` 內已設定好安裝路徑、捷徑、uninstaller；
> 版本號由 `VERSION` 統一管理，打包腳本會自動同步 `MyAppVersion`。

首次啟動會開啟設定頁引導：安裝一次 transcribe.cpp runtime → 在「轉寫」頁按語言篩選並下載模型 → 轉寫。
之後啟動不會再自動彈出設定頁。

### 可攜模式的意義

`portable.flag` 存在時，程式把所有資料都保存在資料夾內部：

| 資料 | 位置 |
|---|---|
| settings.ini | `config\settings.ini` |
| 專屬詞庫 | `config\glossary.json` |
| 引擎 | `engines\` |
| 模型 | `models\` |

沒有 `portable.flag` 時則使用 `%APPDATA%` 使用者目錄存放設定與模型。

## 六、注意事項

- **config\settings.ini 出廠值必須留空**。程式會自動以相對路徑解析
  （例如 ffmpeg 預設找 `bin\ffmpeg.exe`）。切勿把自己機器的絕對路徑
  寫入後發佈，否則其他用户的環境會解析失敗。
- 打包腳本會清空重建 `YumuStudio_Portable\`；如想保留已下載好的
  引擎／模型再分發，請在重新打包前自行備份 `engines\`、`models\`、
  `config\` 三個資料夾。
- `.gitignore` 已排除便攜包內的二進位內容（DLL、exe、engines、models），
  可以放心把整個專案推上 GitHub。
- NVIDIA、AMD 及 Intel GPU 都透過 CPU＋Vulkan runtime 加速，不需要另外打包
  CUDA DLL；沒有可用 Vulkan 裝置時，runtime 會自動回退 CPU。
