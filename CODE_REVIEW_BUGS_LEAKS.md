# 程式碼審查報告：隱蔽 Bug、資源洩漏、過度設計

**範圍**：`src/` 全部 75 個檔案（約 20k 行 C++/Qt 6，MSVC `/utf-8`），重點放在尚未提交的重構
（`downloadjob.*`、`releaseresolver.*` 為新增；`backendinstaller.cpp`、`localmodelmanager.cpp`、`stackanimator.cpp` 被大幅改寫）。
**基準**：HEAD = `fc6e6aa`（僅一個 commit），`git diff` 即本次重構內容。
**方法**：4 個獨立審查（資源生命週期／正確性邊界／重構 diff／過度設計）+ 逐項人工複核；每一條結論都對照實際原始碼行號，並在有疑問時回頭讀完整上下文才寫入。
**不在範圍**：既有 `CODE_REVIEW_REPORT.md` 的安全項目（已標記修復，不重複）；無效能在線 profiling。
**編譯狀態**：已驗證工作區可編譯——`build/YumuStudio.dir/Release/*.obj`（downloadjob/releaseresolver/backendinstaller，06:11）與 `build/Release/YumuStudio.exe`（06:13）皆新於所有被改動的原始檔（05:14–05:59）。以下問題都是「編譯通過但仍然錯了」。

嚴重度：🔴 Critical／🟠 High／🟡 Medium／⚪ Low・nit

---

## 🔴 Critical

### C1. 下載完整性檢查在重構後「靜默失效」（fail-open）
**位置**：`src/downloadjob.cpp:379-404`、`src/releaseresolver.cpp:254-272`、`src/backendinstaller.cpp:352-354,396-397,435-437`

```cpp
// downloadjob.cpp:396
const QString expectedHash = normalizedSha256(source.sha256);
if (!expectedHash.isEmpty() && !SecurityPolicy::verifyFileSha256(m_partPath, expectedHash)) { ... }
```
```cpp
// downloadjob.cpp:454-457
if (value.size() != 64 || !QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(value).hasMatch()) {
    return {};          // ← 任何「不像」的 digest 直接變成「不檢查」
}
```

**為什麼是問題**
1. `normalizedSha256()` 對「非空但格式不符」的 digest 回傳空字串，`verifyCompletedFile()` 便**跳過**雜湊檢查，而不是失敗。HEAD 的 `SecurityPolicy::verifyFileSha256(path, expectedHash.toHex())` 在同樣輸入下是 fail-closed（比對必然不符 → 失敗）。任何被截斷／改動過的 digest 都會由「拒絕」變成「照裝」。
2. `verifyCompletedFile()` 除了 `size > 0` 只剩兩個可選條件：`source.expectedSize >= 0` 與 SHA。HEAD 有第三道保險：
   `git show HEAD:src/localmodelmanager.cpp:519,554-556` → `expectedBytes = reply->header(ContentLengthHeader)`，`expectedBytes > 0 && actualPartSize != expectedBytes` 就失敗。這道檢查在重構後**完全消失**。
3. 新的 fallback 路徑必然落在「無檢查」區：`parseExpandedAssets()` 只從 HTML 抓 `href`，`Asset.sha256` 為空、`Asset.size = -1`（`releaseresolver.cpp:267-271`），於是該資產下載完只驗證「檔案非空」。也就是說，本次重構新增了一條安裝未驗證二進位檔的路徑。
4. 同源的例子：`localmodelmanager.cpp:186,191` 的 Parakeet `.tar.bz2` 只有 URL、沒有 sha256，`LocalModelFile::size` 全專案從未被賦值（見 L1），下載後直接丟給 `tar` 解壓。

**最小修法**
```cpp
// verifyCompletedFile()
if (!source.sha256.trimmed().isEmpty() && expectedHash.isEmpty()) { *error = tr("無法辨識的 SHA-256 格式。"); return false; } // fail closed
if (m_total > 0 && m_received != m_total) { *error = tr("下載檔案大小不符…"); return false; }                                  // 取代 Content-Length 檢查
```
並讓 `parseExpandedAssets()` 至少帶上 `Content-Length`／`expectedSize`，或在該路徑直接拒絕安裝（改走 `fallbackAssets`）。

---

## 🟠 High

### H1. 引擎更新檢查被本次重構改壞（使用者可見功能失效）
**位置**：`src/localmodelmanager.cpp:243-249`（URL）對 `:637-651`（解析）

```cpp
// 243（未提交的改動，7 個引擎全被改）
QUrl("https://api.github.com/repos/ggml-org/whisper.cpp/releases?per_page=30")
// 639-644（解析端沒跟著改）
if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
    finish(false, {}, false, tr("Update service returned invalid JSON."));
...
const QString latest = document.object().value("tag_name").toString();
```

`/releases?per_page=30` 回傳的是 **JSON 陣列**，`isObject()` 恆為 false → 7 個引擎的更新檢查全部回報「Update service returned invalid JSON.」。HEAD 用 `/releases/latest`（單一物件）所以本來是正常的。`settingsdialog.cpp:1614` 與 `mainwindow.cpp:102` 都會顯示這個失敗。

**最小修法**：`const QJsonArray releases = document.isArray() ? document.array() : QJsonArray{document.object()};` 之後取 `releases.first().toObject().value("tag_name")`；或把 URL 改回 `/releases/latest`。

### H2. 取消所有安裝時在迭代中刪除容器元素（UB／可能崩潰）
**位置**：`src/backendinstaller.cpp:1112`（迭代）→ `:154-169` → `:931-940` → `:1093`（`take()`）

```cpp
1112:  for (auto *s : m_sessions) if (s) s->cancelSession();
1093:  auto *session = m_sessions.take(key);      // QMap = std::map 包裝，erase 當前節點
```
`cancelSession()` 在 `m_busy` 時呼叫 `fail()`，`fail()` 同步呼叫 `onSessionFinished()`，後者 `take()` 掉**正在被 range-for 迭代的那個節點**；迴圈接著 `++it`，迭代器已失效。`m_sessions` 是 `QMap<QString, Session*>`（`backendinstaller.h:40`），在 Qt 6 是 `std::map` 包裝，這是明確的 UB。

**觸發**：安裝進行中結束程式，或在安裝進行中切換介面語言（`mainwindow.cpp:614-621` 會 `deleteLater` 舊的 SettingsDialog）→ `~BackendInstaller()`（`:1004`）→ `cancel()`。

**最小修法**：先快照再取消 —— `const auto sessions = m_sessions.values(); for (auto *s : sessions) if (s) s->cancelSession();`

### H3. `tar -tf` 清單程序若啟動失敗，會讓「所有後續模型安裝」永久失效
**位置**：`src/localmodelmanager.cpp:387-390`（連線只有 `finished`，`:391-414`）

```cpp
QProcess *lister = new QProcess(this);
m_extractProcess = lister;
lister->start("tar", {"-tf", archive});           // 沒有 errorOccurred／waitForStarted／findExecutable 預檢
```
Qt 的 `QProcess` 在 `FailedToStart` 時只發 `errorOccurred()`，**不會**發 `finished()`，所以那個 lambda 永不執行 → `m_extractProcess` 永遠非 null → `download():366`（`if (m_downloadJob || m_extractProcess)`）之後對每一次模型下載都回「Another model download is already running.」，直到重啟程式。對照組：`backendinstaller.cpp:589-592` 有 `findExecutable("tar")` 預檢。

**最小修法**：`connect(lister, &QProcess::errorOccurred, ...)` 於 `FailedToStart` 時清 `m_extractProcess`、`deleteLater()`、`finish(false,…)`；或先 `QStandardPaths::findExecutable("tar")`。

### H4. whisper.cpp 路徑的「停止轉寫」是空操作
**位置**：`src/whisperengine.cpp:230`（只在此處發布 PID）vs `:300-330`（CLI 路徑）、`:404-417`、`:419-422`、`:48`

```cpp
// 只有非 whisper 路徑發布 PID
if (childProcessId) childProcessId->store(static_cast<qint64>(runner.processId()), ...);
// stop() 只做兩件都沒用的事
void WhisperEngine::stop() { m_stopRequested = true; killChildProcess(); }
```
`killChildProcess()` 讀 `m_childProcessId`，CLI 路徑從未寫入 → 直接 return；`m_stopRequested` 全專案**沒有任何讀取端**（grep：僅 420、438 兩處賦值）。因此使用預設的 whisper.cpp 引擎時，按下停止後 UI 停在「Stopping transcription...」（`mainwindow.cpp:1001-1005`），要等 2 小時 timeout（`:316-326`）。

**最小修法**：在 `run()` 內用 scope guard 發布並在每個出口歸零 PID（包含 CLI 的 `proc`），或在 CLI 的 `waitForFinished(800)` 迴圈中檢查 `m_stopRequested` 後 `proc->kill()`。

### H5. 失敗後 `.part` 永不清除，且與續傳邏輯組合成「永遠無法完成的下載」
**位置**：`src/downloadjob.cpp:406-413`（`removePartial` 從未被傳 true，5 個呼叫點：114/248/269/312/376）、`:128-135,158-162,337-343`（續傳）、`:263`（416 復原條件）、`:287-295`

```cpp
void DownloadJob::settle(bool ok, const QString &message, bool removePartial) {
    if (!ok && removePartial && !m_partPath.isEmpty()) QFile::remove(m_partPath);   // removePartial 永遠是預設 false
```
* HEAD 會刪：`git show HEAD:src/localmodelmanager.cpp:472`（下載前）、`:633-653`（失敗時，註解標 D-09）。
* 續傳偏移量直接取自 `.part` 大小；而模型檔案全部是 `size = -1`（`localmodelmanager.h:13` 從未被賦值），`source.expectedSize >= 0` 的防護不生效。
* HuggingFace 的 URL 是**可變的** `resolve/main/`（`localmodelmanager.cpp:31,35`）。若上游把同名檔案換成較小的版本，殘留 `.part` 會比實際物件大 → 伺服器回 416 → 416 復原要求 `expectedSize == partSize`（`:263`）不可能成立 → 落入通用錯誤分支（`:287-295`）且**不刪** `.part` → `retryOrAdvance` 因為 `sourceMatches()`（兩邊雜湊都空）保留同一個 `.part` → 每次重試都送同一個錯誤 Range，永遠失敗，只能手動刪檔。
* 附帶影響：取消一個 600 MB–2.5 GB 的下載會留下等大的 `.part`，UI 沒有任何清理入口。

**最小修法**：終局失敗改 `settle(false, message, true)`；在 416 與 `networkError` 分支中，當 `expectedSize < 0` 就先 `QFile::remove(m_partPath)`；並在 catalog 填入 `size`（或刪掉這個欄位）。

### H6. 解壓相關的資源在特定路徑上不會被釋放
**位置**：`src/localmodelmanager.cpp:484`＋`:523`（QProcess）、`:478`＋`:521-522`（QTemporaryDir）

```cpp
m_extractProcess = new QProcess(this);
...
m_extractProcess = nullptr;      // 只有清指標，沒有 deleteLater（同檔的 tar lister 在 :394 有做）
```
以及 `QTemporaryDir *stagingPtr = new QTemporaryDir(...)` 只在掛在 `this` 的 lambda 裡 `delete stagingPtr`：若 manager 先被銷毀（關程式／切語言，見 H2 同一條路徑），連線被丟棄 → 堆上的 `QTemporaryDir`、其磁碟目錄與 `.extract-XXXXXX` 都不會被清掉。

### H7. ffmpeg 啟動失敗時 AudioPeaks 每載入一次洩漏一個 QProcess
**位置**：`src/audiopeaks.cpp:94-98`（失敗分支）＋ `:31-35`（`cancel()` 的逃生門）

```cpp
if (!m_proc->waitForStarted(5000)) { ... emit failed(m_error); }   // m_proc 仍被保留、未 deleteLater
...
connect(m_proc, &QProcess::finished, m_proc, &QProcess::deleteLater);   // 沒啟動過的行程永不發 finished
```
`AudioPeaks` 是 `WaveformWidget` 的 by-value 成員（app 生命週期）。當 ffmpeg 路徑壞掉時（`appconfig.cpp:109-110` 會退化成裸 `"ffmpeg"`），每一次載入媒體都留下一個孤兒 QProcess。

### H8. CutDetector 啟動失敗時整個工作卡死且不報錯
**位置**：`src/cutdetector.cpp:45-58`（只連 `finished`）＋ `:12`（`if (m_process) return;`）、`src/subtitletools.cpp:112-135`

`FailedToStart` 不會發 `finished()` → `m_process` 永遠非 null → 之後 `run()` 直接 return；同時偵測按鈕保持停用、進度條一直轉，且沒有任何錯誤訊息。修法同 H3（連 `errorOccurred`）。

---

## 🟡 Medium

### M1. 時間欄位輸入亂碼會靜默變成 00:00:00
**位置**：`src/subtitleeditor.cpp:236`（判斷）＋ `:37`（`displayToMs` 的 fallback）

```cpp
const bool valid = parsed >= 0 && (col == 1 ? parsed < other : parsed > other);
```
`displayToMs()` 對無法解析的字串一律 `return 0`，因此 `parsed >= 0` 恆真。在 IN 欄輸入 `abc`、`3,5`、`1:2:3,004` 或空字串都會通過驗證並把 `startMs` 設成 0；且 `m_updating` 抑制了 `cellChanged`，格子上仍顯示使用者輸入的字，模型裡卻是 0，匯出後變成 `00:00:00,000 --> …`。
**修法**：`displayToMs(const QString&, bool *ok)`，所有 `toInt()` 帶 ok，並在驗證條件中加入 `ok`。

### M2. 表格編輯與尋找取代沒有記錄 undo 快照 → 下一次 Ctrl+Z 會靜默吃掉使用者的修改
**位置**：`src/subtitleeditor.cpp:246-257`（文字／時間格）、`:395`（取代）、`src/mainwindow.cpp:1392`（套用詞庫）

這些路徑直接改 `m_model->entryAt(i)` 而不呼叫 `beginTimelineEdit()`／`recordHistory()`（對照正確示範：`mainwindow.cpp:1077` 在批次校正前有呼叫）。`undo()` 是快照式，於是 Ctrl+Z 會還原到「更早某次操作」的快照，把剛才的編輯一起抹掉，且沒有任何提示。
**修法**：這三處在第一次變更前呼叫 `m_model->beginTimelineEdit()`。

### M3. 空白專案按「＋ ADD」產生 index 0 的字幕
**位置**：`src/subtitleeditor.cpp:282`（`m_model->appendEntry(e)`）

`appendEntry()` 依設計不記歷史也不 `reIndex()`，而該分支從未設定 `e.index`。結果模型裡是 `0`、`1`，SRT 首行變成 `0`（`mainwindow.cpp:996` 只在轉寫完成後補 `reIndex()`）。
**修法**：改用 `insertEntry(rowCount, e)`（已含 `recordHistory()` 與 `reIndex()`）。

### M4. SRT 匯入只吃「兩位數小時＋逗號」格式，其餘檔案整段遺失
**位置**：`src/subtitlemodel.cpp:198-199,205-227`

```cpp
R"((\d{2}:\d{2}:\d{2},\d{3})\s*-->\s*(\d{2}:\d{2}:\d{2},\d{3}))"
```
`0:00:01,000 --> 0:00:03,000`（一位數小時）與所有 WebVTT 風格的 `00:00:01.000 --> …`（點號）都不匹配；未匹配的該行因為 `inBlock == false` 會被直接丟棄，時間軸與文字行一起消失（若區塊之間沒有空行，該行還會被併進上一則字幕的文字，形成內容污染）。`msToSrtTime` 也不接受 `.` 分隔。
**修法**：放寬為 `(\d{1,2}:\d{2}:\d{2}[,.]\d{1,3})`，並讓 `srtTimeToMs()` 同時接受 `,` 與 `.`。

### M5. 整體平移會把字幕壓成零長度
**位置**：`src/subtitlemodel.cpp:162-165`

```cpp
e.startMs = qMax(qint64(0), e.startMs + offsetMs);
e.endMs   = qMax(qint64(0), e.endMs   + offsetMs);
```
兩端各自 clamp：`[1000,1200]` 平移 −1500 後變成 `[0,0]`，匯出時是無效區間，且時長資訊被破壞。應改為先 clamp 起點再保留長度：`const qint64 len = e.endMs - e.startMs; e.startMs = qMax(0, e.startMs + offset); e.endMs = e.startMs + len;`

### M6. 匯出／轉寫／翻譯在結束程式時會卡住 UI 執行緒
**位置**：`src/ffmpegexporter.cpp:548-556`（匯出，無 kill 機制）、`src/whisperengine.cpp:424-433`、`src/translationengine.cpp:310-318`、`src/subtitlecorrectionengine.cpp:306-313`

四個 destructor 都是 `requestInterruption(); quit(); wait();`，但 worker 從不檢查 `isInterruptionRequested()`。`wait()` 沒有逾時 → 關閉程式時 UI 執行緒會一直等到工作自然結束（匯出最多 60 分鐘、ASR 最多 120 分鐘）。whisper 至少有先殺子行程，`FFmpegExporter` 完全沒有取消／殺行程的路徑，所以 burn-in 匯出中關閉程式是最嚴重的一條。

### M7. 頁面切換動畫期間吃掉滑鼠事件
**位置**：`src/stackanimator.cpp:87-91`（`FadeOverlay` 建構子只設 `WA_NoSystemBackground`）、`:100-106`

```cpp
auto *overlay = new FadeOverlay(stack, from, to);
overlay->resize(stack->size());
overlay->show();
overlay->raise();                     // 全尺寸子 widget，蓋在 QStackedWidget 上面
```
沒有 `setAttribute(Qt::WA_TransparentForMouseEvents, true)`：動畫期間（80–400 ms）的點擊／hover 會送到 overlay，被忽略後沿父鏈往上傳（→ stack → 上層），**不會**傳給底下的頁面，使用者感覺「點了沒反應」。
**修法**：加一行 `overlay->setAttribute(Qt::WA_TransparentForMouseEvents, true);`

### M8. `startExtraction()` 的 PowerShell fallback 是死碼
**位置**：`src/backendinstaller.cpp:589-592`（Extract 任務已擋掉沒有 tar 的情況）對 `:844-861`（fallback）

Extract 任務在 `QStandardPaths::findExecutable("tar").isEmpty()` 時就 `fail()` 了，因此 `startExtraction()` 內「沒有 tar → 寫 extract.ps1 → powershell Expand-Archive」這一整段（約 25 行，含寫入 staging 的腳本檔）永遠不會執行。要嘛移除，要嘛把 tar 預檢移到 `startExtraction()` 內讓 fallback 真正可達。

### M9. 版本比較實際上沒有作用，且會選到 prerelease
**位置**：`src/releaseresolver.cpp:30-47`（`versionParts`/`versionDescending`）、`:307-312`（tie-break）、`:182-203`（未過濾 prerelease）

```cpp
const QRegularExpression re(QStringLiteral(R"((\d+)\.(\d+))"));   // 每組抓兩個數字，patch 位被丟棄
...
return a.asset.name.size() < b.asset.name.size();                 // 版本相同時比「檔名長度」
```
whisper.cpp 的 tag 是 `b4938` 這種形式，完全沒有 `\d+\.\d+` → `versionParts` 回空 → 全部視為同版 → 以檔名長度決勝負（等於任意順序）；`2.0.1` 與 `2.0.9`、`2.0.0` 與 `2.0.0-rc1` 也都比較為相等。另外 HEAD 用 `/releases/latest`（GitHub 會排除 prerelease），新流程在 30 筆 release 中只跳過 `draft`（`:184`），所以現在**可能安裝到 prerelease 資產**。
**修法**：以 `QVersionNumber`／逐段數值比較，沒有數字段時保留 feed 順序（`stable_sort` 天然穩定），並明確決定要不要納入 prerelease。

### M10. ReleaseResolver 的三段式抓取鏈過重
**位置**：`src/releaseresolver.cpp:113-115`（每個請求 30 s 逾時）、`:221`（最多 12 個 tag）、`:236-283`（逐 tag 抓 HTML 資產頁）

重構新增：API → Atom feed → 最多 12 個 `expanded_assets` HTML 頁（用 regex `href\s*=\s*"([^"]+)"` 抓連結），最壞情況約 6 分鐘連續請求才宣告失敗；tag 還是用 `m_tags.at(m_tagIndex - 1)`（`:276-277`）以位置回推，寫進 install.json 的版本可能是錯的。而 API 的 `per_page=30` 已經涵蓋「最新一筆沒有符合資產」，`fallbackAssets`（`backendinstaller.cpp:130-136`）才是為此設計的機制。
**建議**：刪掉 Atom/HTML 兩個階段，保留 API + fallbackAssets。

---

## ⚪ Low / nit

| # | 位置 | 內容 |
|---|---|---|
| L1 | `downloadjob.h:63,75`、`downloadjob.cpp:102,139,195,213,412` | 死狀態：`m_lastRetryAfterSeconds`、`m_lastActivityReceived` 只被寫、從未被讀；`settle()` 的 `removePartial` 從未為 true（見 H5）；`downloadjob.cpp:4,16` 的 `<QCoreApplication>`／`<algorithm>` 未使用 |
| L2 | `localmodelmanager.h:13`、`:434` | `LocalModelFile::size` 從未被賦值 → `if (modelFile.size >= 0 && …)` 的尺寸檢查是死碼（也正是 C1/H5 的成因之一） |
| L3 | `backendinstaller.cpp:204`、`:229,559` | `m_downloadedArchive` 只寫不讀（HEAD 遺留） |
| L4 | `backendinstaller.cpp:937` | `fail()` 直接 `m_process = nullptr` 而不 kill；Session 隨後被 `deleteLater`，會出現 `QProcess: Destroyed while process is still running`（會 kill 並阻塞 UI 執行緒等到子行程結束，可能中斷正在寫 site-packages 的 pip）。`cancelSession()`（`:162-166`）已有正確寫法可沿用 |
| L5 | `localmodelmanager.cpp:610-613` | 在 range-for 中 `abort()`（同步發 `finished`）而 lambda 內 `m_updateReplies.remove()` → 同一類迭代器失效。目前 UI 會禁用按鈕，難以觸發，但屬潛在 UB |
| L6 | `whisperengine.cpp:240` | 成功路徑才把 PID 歸零；timeout（`:233-239`）與非零退出（`:242-248`）分支保留死 PID，`~WhisperEngine`（`:424-433`）之後會對被回收複用的 PID 執行 `taskkill /T /F`（影響取決於 PID 重用，未實測） |
| L7 | `appconfig.cpp:197-205` | `dpapi:` 升級只處理 Translation 金鑰；舊版明文存的 Correction 金鑰要等到下次 `save()`（`:287`）才加密，期間一直以明文留在 `settings.ini` |
| L8 | `downloadjob.cpp:205-211` | 寫入失敗分支清除 `m_cancelled`（`:208`）語意不明：取消狀態不該由 IO 錯誤改寫 |
| L9 | `releaseresolver.cpp:268` | `QUrl::fromPercentEncoding(QFileInfo(url.path()).fileName())` 對已解碼的 `path()` 二次解碼，asset 名稱隨後被拼進路徑（`backendinstaller.cpp:308-309`）。來源是 github.com，屬健壯性問題 |
| L10 | `securitypolicy.h:134-137` | `isAllowedMetadataUrl()`（及其姊妹 `isAllowedDownloadUrl()`）沒有 scheme 檢查，非 https 的 URL 只要 host 對就會通過；重定向版本有檢查，兩者不一致 |
| L11 | `translationengine.cpp:77-130` vs `subtitlecorrectionengine.cpp:77-126` | 近 50 行的 `postJson()`（含 QEventLoop/timeout/redirect/redact）幾乎逐行重複；`buildPrompt`/`parseNumberedLines`/四家 provider 解析也高度雷同（僅 error 字串加了 `tr()`）。可抽成一個 header-only helper |
| L12 | `videopreview.cpp:535-548` | `recreatePlayer()` 只 `deleteLater()` 舊的 `QMediaPlayer`，舊的 `QAudioOutput` 沒處理（`m_audio` 是 `this` 的子物件）→ 每次切換硬體預覽／低清預覽就多留一個 QAudioOutput |
| L13 | `waveformwidget.cpp:417,428` | 在 mousePress 就 `beginTimelineEdit()`；若使用者只是點一下沒拖動，就多留一個「內容不變」的 undo 步，Ctrl+Z 看起來像沒反應 |
| L14 | `appconfig.cpp:80` | `new QSettings(...)` 永不刪除（function-local static singleton）——程序生命週期內一次的刻意洩漏 |
| L15 | `releaseresolver.cpp:307` | 用 `std::stable_sort` 只為取第一筆，`std::max_element` 即可（純風味） |
| L16 | `appupdatechecker.cpp:50` vs `releaseresolver.cpp:105` | 兩個 GitHub metadata 客戶端用了**不同的**重定向白名單：update checker 用下載白名單（含 huggingface/pypi/modelscope），`ReleaseResolver` 用新的 metadata 白名單（只有 github.com）。同一個 host family 兩套規則；順手改成 `isAllowedMetadataRedirect` 即可收窄 |
| L17 | `simpleexportdialog.h:10`、`simpleexportdialog.cpp:2` | `StylePreviewWidget` 的前置宣告與 include 在該翻譯單元完全沒用到（可刪） |

---

## 🧹 過度設計與死碼（可安全刪除，估計 ~360 行）

以下每一條都以「全樹 grep 只有宣告+定義兩處命中」或逐行對照方式複核過。

### E1. 整條「進階匯出」鏈是死路（~153 行）＋ About 頁在騙使用者
`startAdvancedExport`（宣告 `mainwindow.h:58`、定義 `mainwindow.cpp:1207`）全樹只有這兩處命中，而它唯一的消費者 `ExportDialog`（`exportdialog.cpp` 75 行 + `.h` 33 行）只在 `mainwindow.cpp:1213`（也就是該死函式內）被建構。同時 `settingsdialog.cpp:1062` 的說明文字寫著「Ctrl+Shift+E advanced export」，但 `connectSignals`（`mainwindow.cpp:812-822`）完全沒有登記這個快捷鍵（全樹 `Ctrl+Shift+E` 只出現在該字串與 `uilanguage.cpp:145-147`）。
→ 二者選一：加 1 行 `QShortcut` 讓它復活，或刪掉 `mainwindow.cpp:1207-1251`、`mainwindow.h:58`、`exportdialog.*` 與那句說明。

### E2. `#ifdef YUMU_SELFTEST_PROBE` 的自測 API 永遠編不進去（~119 行）
`videopreview.h:63-75`、`videopreview.cpp:1129-1234`（8 個 `probe*` 方法，全樹零呼叫點）；該巨集只在 `CMakeLists.txt:57` 定義，而目標被 `CMakeLists.txt:45` 的 `EXISTS "${CMAKE_SOURCE_DIR}/tests/yumu_selftest.cpp"` 擋住——**`tests/` 目錄不存在**（已用 `Test-Path` 確認），所以這段程式碼在任何可建置的組態下都不會被編譯。可連 `CMakeLists.txt:43-61` 與 `docs/BUILD_FROM_SOURCE.md` 的說明一起移除。

### E3. `ExportWorker` 兩條不可達分支 + 一個死函式（~47 行）
`srtOnly` 在兩個活路徑都是 `false`（`mainwindow.cpp:1175,1197`），唯一設 true 的地方在 E1 的死函式（`:1241`）→ `ffmpegexporter.cpp:142-148` 與其唯一呼叫者 `writeSRT()`（`:411-429`）不可達。`burnSubtitles` 在活路徑硬寫 `true`（`:1173,1195`）→ `ffmpegexporter.cpp:251-271` 的 `-c copy` 分支也不可達。

### E4. 五個零呼叫的公開方法 + 一個死成員
`syncFileBarActive`（`mainwindow.cpp:1397`）、`installSelectedBackend`（`settingsdialog.cpp:1423`，自己的註解就寫「僅為兼容舊調用」，而 grep 證明沒有舊調用）、`BackendCatalog::engineIds`（`:181`）、`BackendCatalog::removeVariant`（`:312`）、`BackendInstaller::findSession`（`:1018`）——各自全樹只有 2 處命中（宣告+定義）。另加 `m_installBackend`（`settingsdialog.h:97`）：只被設成 `nullptr`（`:321`）再被 `Q_UNUSED`，一個從未建構的 QPushButton。

### E5. 七個「legacy alias」與永遠為假的守衛
`mainwindow.cpp:229-233` 把 `m_openQuickButton = m_fileOpenBtn` 等五個指標指向同一物件，而它們唯一的其他用途是 `:650-654` 的 `if (m_openQuickButton && m_openQuickButton != m_fileOpenBtn)`——永遠不可能成立；`m_brandTitle`（`:146`/`:639`）與 `m_statusText`（`:147,160`/`:1341`）同型。`mainwindow.cpp:642-649` 已經無條件重譯那些按鈕，所以刪掉不會掉任何文字。

### E6. i18n 表自我遮蔽：重複鍵讓先出現的條目永遠不會生效
`uilanguage.cpp:24-1612` 是一個巨大的 `QHash` 初始化列表。我用「單行 `{"key", {`」掃描得到 **1149 個條目、1052 個唯一鍵 → 92 個重複鍵、97 行冗餘**（把跨行條目也納入的更嚴格掃描約 99 行）。`QHash` 初始化列表後者勝出，先出現的那條是死條目；且同一組翻譯常同時以中文鍵與英文鍵各存一次（例：`~250 MB` 在 `:1369`/`:1372`/`:345` 出現三次；`General` 在 `:229`/`:665`）。
根因是 13 處 `tr(<執行期 QString>)`（例如 `settingsdialog.cpp:1529` `tr(spec.sizeLabel.toUtf8().constData())`、`:1431`），靜態抽取不到，只好雙鍵並存。→ 建議把表改成單鍵 + 一個 `translate(QString)` 介面，13 處改用它；最低限度也該去重（零風險）。

### E7. 兩套 GitHub metadata 客戶端
`appupdatechecker.cpp`（`/releases/latest` + `QVersionNumber`）與 `releaseresolver.cpp`（`/releases?per_page=30` + 手寫 `versionParts`）抓同一個 API、同樣的 header，但重定向白名單不同（見 L16）、版本比較器不同。`ReleaseResolver`（345 行、3 階段狀態機）只有一個呼叫者。建議先做 L16 的一行收窄，再讓 `ReleaseResolver` 重用 `QVersionNumber`。

### E8. 時間碼格式化／解析各存在 2–3 份
`msToSrtTime` 在 `subtitlemodel.cpp:170`（public static）與 `ffmpegexporter.cpp:14`（file-static 重寫）；`msToVttTime`（`subtitlemodel.cpp:265`）只差分隔符；`srtTimeToMs` 在 `subtitlemodel.cpp:181` 與 `whisperengine.cpp:56`；SRT 區塊解析器兩份共用**逐字相同**的 regex 字面（`subtitlemodel.cpp:199`／`whisperengine.cpp:378`）；SRT 寫出三份。`ffmpegexporter.cpp` 甚至在同一檔案宣告兩次 `overrideTag` regex（`:418`、`:480`）。
（注意：`whisperengine::parseSRT` 是邊解析邊發 `segmentReady`，合併時要保留 callback sink，不能直接換成 `importSRT`。）

### E9. 臨時目錄區塊複製 3 次且已經漂移
`whisperengine.cpp:134-148`、`ffmpegexporter.cpp:158-166`、`ffmpegexporter.cpp:274-289`：同一段 `tempRoot` 解析＋`isSafeTempRoot` 降級邏輯；其中 `:165` **沒有**檢查 `mkpath` 失敗，而 `:281` 有——同一份複製已經不同步。同類：ffmpeg 路徑 fallback 4 份（`whisperengine.cpp:133`、`ffmpegexporter.cpp:140`、`audiopeaks.cpp:54`、`cutdetector.cpp:60`）；畫面尺寸 regex 在同一檔案出現兩次（`ffmpegexporter.cpp:176`、`:301`）。

### E10. 只寫不讀的狀態
`downloadjob.h:63 m_lastRetryAfterSeconds`（只在 `:102` 被寫）、`videopreview.cpp:984-992`（`presetName` 在 6 個分支被賦值後 `Q_UNUSED`——這也是 `uilanguage.cpp:1027` 那個孤兒鍵 `"general"` 的來源）、`backendinstaller.cpp:944 Q_UNUSED(manifest)`、`videopreview.cpp:158 Q_UNUSED(isHwHandle)`。

### E11. 色碼 helper 四份、存檔往返有陷阱
`subtitlestylecard.cpp:29/39/56/65`：`colorHex`（無 alpha）與 `colorHexWithAlpha`（有 alpha）並存，`hexColor` 與 `hexColorWithAlpha` 的差別只在 `s.length() != 6` vs `== 6`。結果 `colorHex` 會寫出 8 位字串，而 `hexColor` 讀不回來（同一份自訂樣式 JSON 的往返陷阱）。

### E12. 兩個逐字相同的封包安全轉接函式
`backendinstaller.cpp:53` `isSafeArchiveName()` 與 `localmodelmanager.cpp:39` `isSafeArchiveMember()` 都只是 `ArchiveUtil::isSafeMemberName()` 的一行 forwarder（`archiveutil.h:11` 已 inline）。直接呼叫原函式即可（也避免下一個人再造第三個名字）。

### E13. 包一個 QString 的 struct
`ffmpegexporter.cpp:327-340`：`struct Config { QString vf; };` 只用一次，`QStringList` 即可。

### E14. 巨大 UI 函式與「建置／重譯」清單複製
`subtitlestylecard.cpp:144-521`（378 行）、`mainwindow.cpp:169-516`（348 行）、`settingsdialog.cpp:240-549`（310 行）、`simpleexportdialog.cpp:41-287`（247 行）、`videopreview.cpp:161-395`（235 行）。其中組合框項目清單在建置與重譯各寫一次：`mainwindow.cpp:273-306` 對 `:669-680`、`:387-398` 對 `:686-693`——新增一個解析度要改兩處，漏改會讓使用者選取的項目在切換語言後跑掉。**這是本清單風險最高的一項，建議最後做並逐卡片視覺驗證。**

---

## ✅ 已修復（本輪，2026-09-27）

依你的選擇「Critical/High + 零風險死碼清理」執行，並以 `cmake --build build --config Release` 驗證：全部改動的翻譯單元重新編譯、連結成功（`build/Release/YumuStudio.exe` 已更新，無錯誤無警告）。

| 項目 | 位置（修改後） | 做了什麼 |
|---|---|---|
| **C1** | `downloadjob.cpp:380-414` | `verifyCompletedFile()` 改為 fail-closed：`source.sha256` 非空但格式無法辨識 → 直接拒絕安裝；並新增「已消費位元組 == 總量」檢查（`m_total > 0 && m_received != m_total`）補回重構時丟掉的 Content-Length 斷言 |
| **H1** | `localmodelmanager.cpp:663-684` | 更新檢查同時接受陣列（`/releases?per_page=30`）與物件（`/releases/latest`）payload；跳過 draft，prerelease 僅在沒有更新版本時採用 |
| **H2** | `backendinstaller.cpp:1107-1111` | `cancel()` 改為先 `m_sessions.values()` 快照再逐一 `cancelSession()`，不再在迭代中 erase |
| **H3** | `localmodelmanager.cpp:390-406` | 先 `QStandardPaths::findExecutable("tar")` 預檢，並為 tar lister 補上 `errorOccurred` → `FailedToStart` 時清 `m_extractProcess`、`deleteLater()`、`finish(false,…)`，不再卡死後續所有模型安裝 |
| **H4** | `whisperengine.cpp:20-41,53-64,152,197,270-281,368-374,393`；`whisperengine.h:35-38,48`；`mainwindow.cpp:989` | 新增 `ChildProcessIdGuard`（每個出口都歸零 PID）並在 ffmpeg 抽取、Python runner、whisper-cli 三條路徑發布 PID；`m_stopRequested` 改為 `std::atomic<bool>` 且**真的被讀取**（CLI/runner 的等待迴圈改為 800 ms 輪詢並可立即中止）；停止時回報「已由使用者停止轉寫。」，`MainWindow::onTranscriptionFinished` 因此不再彈出假的失敗對話框 |
| **H5** | `downloadjob.cpp:286-291,395` | HTTP 416 且無法用 `expectedSize` 驗證殘檔時，先刪除 `.part` 再重試（可自癒上游 `resolve/main/` 檔案變小的情況）；終局失敗改 `settle(false, message, true)` 清掉殘檔（回復 HEAD 的 D-09 行為）；順手移除語意錯誤的 `m_cancelled = false;` |
| **E1** | `mainwindow.cpp:806-808` | 補上 `Ctrl+Shift+E` → `startAdvancedExport()`，About 頁宣稱的進階匯出終於可按（同時修好該處被吃掉換行的 `connect`） |
| **E2** | `videopreview.h:60-63`、`videopreview.cpp`（刪 5,354 字元）、`CMakeLists.txt:40-41`、`docs/BUILD_FROM_SOURCE.md`、`docs/EDITORIAL_GRID_REDESIGN.md` | 刪除永遠編不進去的 `YUMU_SELFTEST_PROBE` API（8 個方法）、無法成立的 CMake 自測目標與文件中的相關承諾 |
| **E4** | `mainwindow.{h,cpp}`、`settingsdialog.{h,cpp}:321`、`backendcatalog.{h,cpp}`、`backendinstaller.{h,cpp}` | 刪除 5 個零呼叫公開方法（`syncFileBarActive`、`installSelectedBackend`、`engineIds`、`removeVariant`、`findSession`）與死成員 `m_installBackend` |
| **E5** | `mainwindow.{h,cpp}` | 刪除 7 個 legacy alias 成員與永遠為假的守衛（`m_brandTitle`、`m_statusText`、5 個 `m_*QuickButton`） |
| **E10** | `downloadjob.h:60,71`＋`downloadjob.cpp`、`videopreview.cpp:984-991`、`uilanguage.cpp` | 刪除只寫不讀的 `m_lastRetryAfterSeconds`／`m_lastActivityReceived`、`presetName` 的 6 個死賦值與孤兒 i18n 鍵 `"general"`；新增本輪新字串的字典條目（停止轉寫、416 續傳、SHA-256 格式、兩條 tar 訊息），維持「tr() 字面全部有字典」的既有約定 |

**未修（依你選擇的範圍刻意保留）**：Medium 以下項目（M1–M10、L1–L17）與 E3／E6–E9／E11–E14 全部原樣保留，其中 **M1／M2／M3**（字幕編輯的資料靜默損毀）與 **M6**（結束程式時 UI 卡住）是下一批最值得動的。

**尚未實機驗證**：以上皆為編譯層級驗證＋逐行複核，沒有跑起來做互動測試。若要，我建議優先實測三條：①設定→檢查引擎更新是否恢復正常；②無 tar 的環境下模型安裝失敗後能否再試；③whisper.cpp 轉寫中按停止是否立即回到可用狀態。

---

## 檢查過且確認沒問題（供後續審查省去重工）

* **DownloadJob 生命週期**：所有結束路徑都走 `cleanupReplyAndFile()`（`:416-429`：先 disconnect 再 abort 再 deleteLater；檔案 close+deleteLater）；`m_reply` 是 `QPointer`；stall timer 在 `settle()` 停掉；retry 的 `singleShot` 以 job 為 context。
* **重入安全**：`fail()` 先設 `m_busy=false` 才取消 resolver/download（`backendinstaller.cpp:934-936`），使同步 re-entry 的 handler 立即 return；`settle()` 有 `m_running` 守門（`:408`），不會重複發 `finished`。
* **序列化**：`runNext()` 不會同時開兩個工作（`:504-508`）；`LocalModelManager::download()` 拒絕並行（`:366`）；`downloadNext()` 只在 job 的 `finished` 內、指標已歸零後再進入。
* **路徑／封包安全**：`isSafeMediaInputPath` 各呼叫點（`whisperengine.cpp:25`、`ffmpegexporter.cpp:83,150`、`audiopeaks.cpp:49`、`cutdetector.cpp:13`）未被本次重構動到；`tar -tf` 清單驗證（`backendinstaller.cpp:607-616`）、模型解壓的 symlink／`..`／canonical containment（`localmodelmanager.cpp:404-410,495-519`）保持完整。
* **rebuild 對照**：`fallbackAssets`（`backendcatalog.cpp:70-76` 與 cublas 兩筆）的名稱、大小、digest 與 GitHub release API 一致；`BackendAsset` 為純新增；`backendinstaller.cpp` 刪掉的那些 include 在檔案內確實已無引用。
* **stackanimator 重寫**：`FadeOverlay` 收進匿名 namespace、`StackAnimator::Direction` 對外（`settingsdialog.cpp:1086-1089` 已同步）、`DeleteWhenStopped` 與 `deleteLater()` 配對正確（不會洩漏 `QVariantAnimation`）；原本未初始化的 `QPixmap(sz)` 改成 `fill(Qt::transparent)`。
* **undo/redo 堆疊機制**：快照順序、redo 分支失效、100 筆上限、`m_suppressHistory` 的使用都正確（M2 是「繞過」而機制本身沒錯）；`removeEntries()` 的降序刪除正確。
* **其他已確認正確**：`msTo`/`srtTimeToMs` 的整數運算（無進位到 1000 的路徑）、四種格式寫出時都顯式 `setEncoding(Utf8)`、DPAPI 的 base64 來回與 `CryptProtectData` 記憶體釋放、`subtitlerefiner` 的比例時間運算與 nearest-cut 搜尋、`hardwareprobe` 的數值邊界、`appupdatechecker` 的所有刪除路徑、`learnedterms` 的分詞邊界。
* **編譯**：工作區（含未提交重構）已可完整編譯並連結，見開頭說明。

---

## 建議修復順序

1. **C1**（完整性驗證 fail-open）與 **H1**（更新檢查已壞）—— 一個是安全 regression、一個是使用者立刻會遇到的功能失效。
2. **H2**（迭代中 erase 的 UB）、**H3**（模型安裝卡死）、**H4**（Stop 無效）—— 都是「一次點擊就踩到」的高影響缺陷。
3. **H5/H6/H7/H8**（資源與狀態清理）＋ **M1/M2/M3**（字幕編輯的資料靜默損毀）。
4. 零風險死碼清理：**E1–E5、E10**（約 350 行，含 About 頁那條假快捷鍵；E1 要先決定意圖是「復活」還是「刪除」）。
5. **E6**（i18n 去重）→ **L16**（一行收窄白名單）→ **E8/E9/E11–E13**（合併重複實作，每個都要做一次往返驗證）。
6. **E14**（UI 佈局切分）最後做，風險最高、收益最慢。
