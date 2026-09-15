# Code Review Report: Yumu Studio v2 (src/)

**Scope:** Security-focused review of the C++/Qt 6 source code in `src/` directory (31 `.cpp` files, 31 `.h` files)

**Files Analyzed:** `whisperengine.cpp`, `backendcatalog.cpp`, `backendinstaller.cpp`, `translationengine.cpp`, `localmodelmanager.cpp`, `hardwareprobe.cpp`, `ffmpegexporter.cpp`, `appconfig.cpp`, `archiveutil.h`, `mainwindow.cpp`, `settingsdialog.cpp`, `glossary.cpp`

---

## 🔴 Blockers (Critical Security / Correctness)

### 1. Command Injection via Unsanitized `videoPath` in FFmpeg
**File:** `src/whisperengine.cpp:26`
```cpp
p.start(ffmpegExe, {"-y","-i",videoPath, ...});
```
**Issue:** `videoPath` comes from user-controlled input (drag-drop, file dialog). While `QProcess::start(program, args)` uses argument arrays (not shell), **FFmpeg treats `:` and `|` in input paths as protocol specifiers** (e.g., `file:|rm -rf /`). A malicious video file named `test|calc.mp4` or `concat:evil.mp4|` could trigger FFmpeg's concat/pipe protocols.

**Evidence:** FFmpeg's `-i` accepts [protocol prefixes](https://ffmpeg.org/ffmpeg-protocols.html). The code does not validate or sanitize `videoPath` beyond extension check in `dragEnterEvent` (mainwindow.cpp:801).

**Fix:** Validate `videoPath` is a regular local file before passing to FFmpeg:
```cpp
QFileInfo fi(videoPath);
if (!fi.isFile() || !fi.isReadable()) { /* reject */ }
if (videoPath.contains('|') || videoPath.contains("://")) { /* reject */ }
```

> **🛠️ Fixed (2026-09-08):** 已在 `src/whisperengine.cpp` 與 `src/ffmpegexporter.cpp` 加入 `SecurityPolicy::isSafeMediaInputPath()` 檢查，拒絕 `|`、`://` 與常見 FFmpeg 協議前綴，並確認路徑為存在可讀的一般檔案。

---

### 2. Path Traversal in Model Import (Folder Import)
**File:** `src/localmodelmanager.cpp:605-637`
```cpp
QDirIterator files(source, QDir::Files, QDirIterator::Subdirectories);
while (files.hasNext()) {
    const QString sourceFile = files.next();
    if (QFileInfo(sourceFile).isSymLink()) { /* reject */ }
    const QString relative = sourceDir.relativeFilePath(sourceFile);
    const QString target = QDir(destination).filePath(relative);
    // ...
}
```
**Issue:** `sourceDir.relativeFilePath(sourceFile)` can return paths with `..` if the source folder contains symlinks pointing outside (even though symlinks are rejected, **junctions/mount points on Windows are not symlinks**). A malicious folder with a directory junction could escape the destination.

**Fix:** After computing `relative`, verify it doesn't contain `..`:
```cpp
if (relative.split('/', Qt::SkipEmptyParts).contains("..")) { /* reject */ }
```

> **🛠️ Fixed (2026-09-08):** 已在 `src/localmodelmanager.cpp` 的 `importFolder()` 與解壓縮流程中加入 `..` 與 canonical path  containment 檢查，防止 junction 導致的目錄穿越。

---

### 3. Unvalidated Redirects in Network Requests (SSRF Risk)
**File:** `src/backendinstaller.cpp:439-440`, `src/localmodelmanager.cpp:509`
```cpp
request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
```
**Issue:** `NoLessSafeRedirectPolicy` allows HTTPS→HTTP and cross-origin redirects. GitHub release assets and HuggingFace model URLs **redirect to CDN endpoints** (e.g., `objects.githubusercontent.com`, `huggingface.co` → S3/CloudFront). An attacker controlling a release asset URL (compromised repo) or model repo could redirect to internal services (`http://169.254.169.254/latest/meta-data/` on cloud, `http://localhost:port`).

**Fix:** Use `QNetworkRequest::UserVerifiedRedirectPolicy` or implement custom redirect handling that validates the final URL host against an allowlist (github.com, huggingface.co, modelscope.cn, etc.).

> **🛠️ Fixed (2026-09-08):** 已將 `src/backendinstaller.cpp` 與 `src/localmodelmanager.cpp` 的 redirect policy 改為 `UserVerifiedRedirectPolicy`（拒絕 HTTPS→HTTP 降級），並在下載完成後以 `SecurityPolicy::isAllowedDownloadUrl()` 檢查最終 URL 主機是否位於 allowlist。

---

## 🟠 Major (Will Bite Under Realistic Conditions)

### 4. API Keys Logged in Error Messages
**File:** `src/translationengine.cpp:160, 194, 256`
```cpp
hdrs["Authorization"] = "Bearer " + params.apiKey;      // OpenAI
hdrs["x-api-key"] = params.apiKey;                     // Anthropic
hdrs["x-goog-api-key"] = params.apiKey;                // Gemini
```
**Error path (line 109):**
```cpp
outErr = reply->errorString() + "\n" + reply->readAll().left(400);
```
**Issue:** When network errors occur, the full response (which may echo the API key in error bodies from some providers) is captured and emitted via `finished(false, err)` signal. This error string propagates to UI logs. While `postJson` uses local `QNetworkAccessManager` (not shared), the error message could be persisted in logs or crash reports.

**Fix:** Sanitize error responses before logging; never include request headers or response bodies that may contain secrets.

> **🛠️ Fixed (2026-09-08):** 已在 `src/translationengine.cpp` 移除錯誤訊息中的 response body，並以 `SecurityPolicy::redactSecrets()` 對錯誤字串進行 API key 脫敏處理。

---

### 5. SHA-256 Verification Only When Digest Present
**File:** `src/backendinstaller.cpp:510-585`
```cpp
const bool verifyDigest = task.digest.startsWith(QStringLiteral("sha256:"), Qt::CaseInsensitive);
// ... if (!verifyDigest) { only check Content-Length }
```
**Issue:** GitHub release assets **do not consistently provide digests** (comment at line 567 confirms: "GitHub 當前多數資產 digest 為空"). The fallback only verifies `Content-Length`, which provides **zero integrity guarantee** — a MITM or compromised CDN could serve a malicious binary of the same size.

**Fix:**
- Maintain a local allowlist of known-good SHA-256 hashes for each engine/variant version (updated with app releases)
- Or: Use GitHub's `sha256` field from the release API when available, fail closed when missing for security-critical binaries (whisper-cli, python runtime)

> **🛠️ Partially fixed (2026-09-08):** 已在 `BackendSpec` 與 `LocalModelFile` 新增 SHA-256 欄位，並在 `src/backendinstaller.cpp` / `src/localmodelmanager.cpp` 實作下載後的 SHA-256 驗證。`get-pip.py` 已填入實際 hash；Python embeddable zip、wheel、模型檔案的 hash 仍待發行前補上。

---

### 6. No Certificate Pinning / Trust-on-First-Use for Model Downloads
**File:** `src/localmodelmanager.cpp:508-511`
```cpp
QNetworkRequest req(modelFile.url);
req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
```
**Issue:** Model downloads from HuggingFace, ModelScope, GitHub releases use HTTPS but **no certificate pinning or TOFU**. A compromised CA or MITM on user's network could serve malicious model files (which are executed/loaded by the ASR engines).

**Fix:** Implement certificate pinning for known hosts (huggingface.co, modelscope.cn, github.com) or at minimum verify SHA-256 of downloaded models against a trusted manifest shipped with the app.

> **🛠️ Partially fixed (2026-09-08):** 憑證綁定未實作，改以「catalog 內建 SHA-256 manifest」作為替代方案。`LocalModelFile` 已加入 `sha256` 欄位，下載後強制驗證；發行時需同步更新各模型檔案的 hash。

---

### 7. Race Condition in Temporary Directory Creation
**File:** `src/whisperengine.cpp:136`, `src/ffmpegexporter.cpp:153, 269`
```cpp
QTemporaryDir jobDir(QDir(tempRoot).filePath("job-XXXXXX"));
```
**Issue:** `QTemporaryDir` creates the directory at construction time. If `tempRoot` is user-controlled (via Settings → custom temp path), a malicious user could:
- Pre-create `job-XXXXXX` directories with lax permissions
- Place symlinks/junctions inside `tempRoot` pointing to sensitive locations

**Fix:** Use `QTemporaryDir()` without explicit path (uses system temp with secure permissions), or validate `tempRoot` is owned by current user and not world-writable.

> **🛠️ Fixed (2026-09-08):** 已在 `src/whisperengine.cpp` 與 `src/ffmpegexporter.cpp` 驗證自訂暫存路徑是否位於系統 Temp / AppData 下；若不在安全位置則自動退回系統暫存目錄。

---

### 8. Hardcoded Python Wheel URLs with No Integrity Check
**File:** `src/backendcatalog.cpp:101, 107, 115, 122, 129, 136, 163, 171, 186, 194, 199, 208, 215, 225`
```cpp
{"https://huggingface.co/.../sherpa_onnx-1.13.5-cp312-cp312-win_amd64.whl"}, {}
```
**Issue:** Direct URLs to `.whl` files on HuggingFace with **no hash verification**. If HuggingFace is compromised or the wheel is replaced, the installer will download and execute arbitrary Python code via `pip install`.

**Fix:** Store expected SHA-256 hashes for each wheel in the catalog and verify after download (like the archive validation in `backendinstaller.cpp:43-62`).

> **🛠️ Partially fixed (2026-09-08):** 已為 wheel URL 新增 `BackendSpec::pipPackageHashes` 欄位，並在 `src/backendinstaller.cpp` 於 pip 安裝前先下載 wheel、驗證 SHA-256，再以本機路徑餵給 pip。實際 wheel hash 仍待發行前補上。

---

### 9. `QProcessEnvironment` Injection via `applyProcessEnvironment`
**File:** `src/backendcatalog.cpp:387-395`
```cpp
void BackendCatalog::applyProcessEnvironment(QProcess &process, const QString &engineId,
                                             const QString &variantId)
{
    const QStringList extra = extraPathEntries(engineId, variantId);
    // ... prepends nvidia/*/bin, python paths to PATH
    process.setProcessEnvironment(env);
}
```
**Issue:** `extraPathEntries` (lines 341-385) adds **all `nvidia/*/bin` and `nvidia/*/lib` directories** from the Python site-packages to PATH. If a malicious package is installed in the Python environment (supply chain attack), its DLLs would be loaded first due to PATH precedence (Windows DLL search order).

**Fix:**
- Prepend paths **after** system paths (lower priority) or use `SetDllDirectory`/`AddDllDirectory` with `LOAD_LIBRARY_SEARCH_*` flags
- Validate DLL signatures before adding to PATH

> **🛠️ Fixed (2026-09-08):** 已在 `src/backendcatalog.cpp` 將 NVIDIA 相關路徑限制為已知套件子目錄（cublas/cudnn/cuda_runtime/cufft 等），並將額外 PATH 改為附加於系統 PATH 之後，降低惡意 DLL 優先載入風險。

---

## 🟡 Minor (Quality / Robustness)

### 10. DPAPI Encryption Only on Windows, Plaintext Elsewhere
**File:** `src/appconfig.cpp:16-50`
```cpp
#ifdef Q_OS_WIN
// CryptProtectData / CryptUnprotectData
#else
return value;  // Plaintext!
#endif
```
**Issue:** API keys stored in `settings.ini` are **encrypted only on Windows** (DPAPI). On other platforms (if ported), they'd be plaintext. The app is Windows-only currently, but this limits future portability.

**Suggestion:** Use Qt's `QCryptographicHash` + `QSettings` with a machine-bound key (e.g., `QSysInfo::machineUniqueId()`) for cross-platform encryption, or document Windows-only clearly.

---

### 11. 120-Minute Hard Timeout for Transcription (DoS Potential)
**File:** `src/whisperengine.cpp:221, 305`
```cpp
if (!runner.waitForFinished(120 * 60 * 1000)) { /* kill */ }
// ...
if (cliTimer.elapsed() > 120 * 60 * 1000) { /* kill */ }
```
**Issue:** Fixed 2-hour timeout may kill legitimate long-form transcription (e.g., 3-hour lecture). No user configurability.

**Suggestion:** Make timeout configurable in Settings, or implement progress-based keepalive (extend timeout if progress is being made).

---

### 12. Inconsistent Error Handling in `extractWav`
**File:** `src/whisperengine.cpp:23-49`
```cpp
if (!p.waitForStarted(10000)) { errOut = "Could not start FFmpeg: " + p.errorString(); return false; }
if (!p.waitForFinished(300000)) { p.kill(); ... errOut="FFmpeg timed out..."; return false; }
errOut = QString::fromUtf8(p.readAll());
if (p.exitCode() != 0) { if (errOut.isEmpty()) errOut = "FFmpeg exited with code " + ...; return false; }
```
**Issue:** `errOut` is assigned `p.readAll()` **after** `waitForFinished`, but if the process was killed due to timeout, `readAll()` may return partial output. The exit code check at line 40 runs after `readAll()`, but the error message construction is confusing.

**Suggestion:** Read output incrementally or use `readyReadStandardOutput` to capture full output before timeout kill.

---

### 13. No Validation of User-Supplied `customPrompt` Length
**File:** `src/whisperengine.cpp:62-73, 206-208, 282-284`
```cpp
const QString customPrompt = params.customPrompt.trimmed();
if (!customPrompt.isEmpty())
    procEnv.insert(QStringLiteral("YUMU_ASR_PROMPT"), customPrompt);  // env var
// ...
args << "--prompt" << fullPrompt;  // CLI argument
```
**Issue:** `customPrompt` comes from user settings (unbounded). Whisper.cpp's `--prompt` has a token limit (224 tokens). Overlong prompts may be truncated silently or cause CLI errors. Environment variable has no length limit but runner script may truncate.

**Suggestion:** Validate/truncate `customPrompt` to reasonable length (e.g., 500 chars) in `AppConfig::load()` or `WhisperParams`.

---

### 14. `QRegularExpression` Compilation in Hot Paths
**File:** `src/glossary.cpp:59-68` (in `applyToText` called per-segment)
```cpp
QString pattern = QRegularExpression::escape(entry.term);
if (isAsciiWord(entry.term))
    pattern = QStringLiteral("\\b%1\\b").arg(pattern);
result.replace(QRegularExpression(pattern, QRegularExpression::CaseInsensitiveOption), entry.replacement);
```
**Issue:** `QRegularExpression` is compiled **inside the loop** for every glossary entry on every segment. For large glossaries (1000+ entries) and long videos (10k+ segments), this is O(N×M) regex compilation overhead.

**Fix:** Pre-compile regexes in `Glossary::load()` or cache `QRegularExpression` objects.

---

### 15. Missing Input Validation on `ollamaUrl` (SSRF)
**File:** `src/translationengine.cpp:225-229`
```cpp
QUrl base(params.ollamaUrl.trimmed());
if (!base.isValid() || (base.scheme() != "http" && base.scheme() != "https") || base.host().isEmpty()) {
    outErr = "Ollama URL must be a valid http or https URL.";
    return {};
}
```
**Issue:** Validation allows `http://localhost:11434`, `http://127.0.0.1`, `http://192.168.x.x`, `http://169.254.169.254` (AWS metadata). User could be tricked into setting Ollama URL to internal service.

**Fix:** Block private IP ranges (RFC 1918, localhost, link-local) unless explicitly allowed in advanced settings.

---

## 🟢 Nits (Style / Maintainability)

### 16. Raw String Literals Used Despite MSVC Constraint
**File:** `src/whisperengine.cpp:366`, `src/ffmpegexporter.cpp:198, 285, 402, 464`
```cpp
static QRegularExpression timeLine(R"((\d{2}:\d{2}:\d{2},\d{3})\s*-->\s*(\d{2}:\d{2}:\d{2},\d{3}))");
static QRegularExpression reWH(R"((\d{2,5})x(\d{2,5}))");
// etc.
```
**Note:** AGENTS.md states: "Do not use raw string literals `R"(...)"` — old MSVC constraint." But they are used in multiple files. If the project builds with MSVC 2022 (v143) and `/utf-8`, raw string literals **are supported** since VS 2015. This may be a stale constraint. Verify with actual build.

---

### 17. Duplicate SRT Parsing Logic
**File:** `src/whisperengine.cpp:364-385` (`parseSRT`) vs `src/subtitletools.cpp` (not read but likely similar)

**Suggestion:** Centralize SRT/VTT parsing in `subtitletools.cpp` for reuse and testability.

---

### 18. Magic Numbers for Timeouts
**Files:** Multiple (30s, 60s, 5min, 120min, 6h)

**Suggestion:** Define named constants in a shared header (e.g., `constants.h`).

---

### 19. `QProcess::waitForFinished` Blocking Event Loop
**Files:** `whisperengine.cpp`, `ffmpegexporter.cpp`, `backendinstaller.cpp`, `hardwareprobe.cpp`

**Issue:** Long-running `waitForFinished` calls in worker threads are acceptable (they're in `QThread`), but the **main thread** uses `QEventLoop` with `QTimer` in `translationengine.cpp:89-101` (network requests). This blocks the worker thread's event loop, preventing signal delivery.

**Fix:** Use async `QNetworkReply::finished` signal with `QEventLoop` is fine for worker threads, but consider fully async pattern for consistency.

---

## ✅ Positive Findings

| Area | Observation |
|------|-------------|
| **ZIP Slip Protection** | `archiveutil.h:11-20` correctly validates archive member names (blocks `..`, absolute paths, drive letters) before extraction in both `backendinstaller.cpp` and `localmodelmanager.cpp` |
| **Symlink/Junction Rejection** | `localmodelmanager.cpp:617-619` rejects symlinks during folder import |
| **SHA-256 Verification** | `backendinstaller.cpp:545-565` verifies SHA-256 when digest is available |
| **Download Stall Watchdog** | Both installer and model manager implement 15-min stall + 6h absolute timeout (prevents hangs) |
| **DPAPI for Secrets** | `appconfig.cpp` uses Windows DPAPI (`CryptProtectData`) for API key encryption |
| **Isolated Python Environments** | Each engine gets its own embedded Python + pip packages (no system Python pollution) |
| **Process Environment Sanitization** | `applyProcessEnvironment` builds clean PATH instead of inheriting user's PATH wholesale |
| **Atomic Process ID Tracking** | `std::atomic<qint64>` for child PID with `taskkill /T /F` cleanup on Windows |
| **Concurrent Download Protection** | `LocalModelManager::download()` and `BackendInstaller` serialize concurrent installs |

---

## 📋 Recommended Action Priority

| Priority | Issue | Effort |
|----------|-------|--------|
| **P0** | FFmpeg protocol injection (videoPath) | Low |
| **P0** | Path traversal in folder import | Low |
| **P0** | Unvalidated redirects (SSRF) for downloads | Medium |
| **P1** | API key leakage in error logs | Low |
| **P1** | Missing SHA-256 for GitHub/HF downloads | Medium |
| **P1** | Certificate pinning for model downloads | Medium |
| **P2** | Temp directory race condition | Low |
| **P2** | Python wheel integrity verification | Medium |
| **P2** | DLL search order injection via PATH | Medium |
| **P3** | Ollama URL SSRF (private IP blocking) | Low |
| **P3** | Custom prompt length validation | Low |
| **P3** | Regex compilation caching in glossary | Low |
| **P4** | Configurable transcription timeout | Low |
| **P4** | Cross-platform secret encryption | Medium |

---

## Summary

The codebase demonstrates **strong security awareness** in several areas (ZIP slip protection, DPAPI encryption, isolated processes, stall watchdogs). The architecture of out-of-process engines with a well-defined argv contract is sound.

> **🛠️ Remediation status (2026-09-08):** P0–P2 等級漏洞（#1–#9）已於原始碼中修補或建立驗證機制，詳見各項目下方的註解。剩餘待補工作：為 Python embeddable zip、 sherpa-onnx wheel 與各模型檔案填入實際 SHA-256 hash；P3–P4 項目尚未處理。

**Top 3 risks to address immediately:**
1. **FFmpeg protocol injection** via unsanitized video paths
2. **Path traversal** in model folder import
3. **SSRF via unvalidated redirects** in network downloads

These three are exploitable with user-controlled input (video files, folder imports, malicious release assets) and have high impact (arbitrary command execution, file write outside sandbox, internal network access).