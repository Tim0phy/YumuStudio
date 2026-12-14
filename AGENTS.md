# AGENTS.md

## Overview

Yumu Studio is a Windows-only Qt 6 (Widgets, C++17, MSVC 2022) desktop app for transcribing media into editable subtitles and exporting video with burned-in styles. ASR runs out-of-process in `yumu-transcribe.exe` against the official transcribe.cpp GGUF runtime (pinned v0.5.1); there is no Python runtime and no direct link to the native ABI. UI strings are Traditional Chinese / English (`tr()` + `i18n/*.ts`).

## Build, test, package

- Qt 6.7–6.11 MSVC 2022 64-bit, VS 2022, CMake ≥ 3.20. **MinGW Qt will not work** (rebuild_all.ps1 rejects it explicitly).
- Build: `powershell -ExecutionPolicy Bypass -File scripts\rebuild_all.ps1` (auto-detects Qt under `C:\Qt\*\msvc2022_64`, or pass `-QtPath`; `-Clean` wipes `build/`), or manually: `cmake -B build -S . -DCMAKE_PREFIX_PATH="C:\Qt\6.11.0\msvc2022_64"` then `cmake --build build --config Release --parallel`.
- Outputs: `build\Release\YumuStudio.exe` and `build\Release\yumu-transcribe.exe` (the bridge must sit next to the app exe).
- Tests: `ctest --test-dir build -C Release --output-on-failure`. Tests use `QT_QPA_PLATFORM=offscreen` (set by the test harness), so no display is needed. New tests go in `tests/` via the `yumu_add_test` helper in `tests/CMakeLists.txt`.
- UI string coverage: `powershell -File scripts\check_i18n.ps1` verifies every `tr()` string exists in both `i18n/yumu_en.ts` and `i18n/yumu_zh_TW.ts` (exit 1 = missing entries). Add new strings to both files — do not add a C++ translation map.
- Version: root `VERSION` (MAJOR.MINOR.PATCH) is the single source of truth, read by CMake and `src/version.rc.in`. Bump only via `scripts\bump_version.ps1` (increments patch, syncs `scripts/YumuStudio.iss` and docs). Packaging: `scripts\make_portable.bat` (windeployqt + portable.flag layout), `scripts\make_installer.bat` (runs make_portable then Inno Setup). Neither bumps the version — run bump_version.ps1 first for a release.
- No CI. `ctest` and `check_i18n.ps1` are run manually.
- `build.old-*/` snapshots, `Releases/`, `bin/`, `YumuStudio_Portable*/`, `build_log*.txt` are generated artifacts — do not edit or commit them.
- Some `scripts/*.ps1` contain Traditional-Chinese comments in a legacy codepage (no UTF-8 BOM); they display as mojibake in UTF-8 editors. Don't "fix" the encoding blindly.

## Architecture — where to start

- **App bootstrap / paths / config** — `src/main.cpp` + `src/appconfig.cpp`: startup, portable detection (`portable.flag` / `portable.ini` next to the exe), FFmpeg/runtime lookup, DPAPI-protected keys, app-wide proxy. `AppPaths` and `TranscriptionSettings` are the only persisted transcription roots; keep the `Whisper` → `Transcription` migration and `dpapi:` secret upgrade-on-load intact.
- **Subprocess safety frontier** — every FFmpeg / downloaded-runtime invocation must pass input, temp root and prompt through `src/securitypolicy.h` (`isSafeMediaInputPath`, `isSafeTempRoot`, `sanitizePrompt`; header-only, stateless). Call sites: `transcriptionengine.cpp`, `ffmpegexporter.cpp`, `audiopeaks.cpp`, `cutdetector.cpp`. Never skip these for "known good" paths.
- **Transcription orchestration** — `src/transcriptionengine.cpp` (`TranscriptionWorker::run`): worker-in-`QThread`, private `QTemporaryDir`, 16 kHz mono WAV extraction, speech-region selection, JSONL batch to `yumu-transcribe.exe`, timestamp mapping, cancellation + 120-min timeout. Native-timestamp models run the whole media; others are segmented and mapped back to source time. Results are emitted as `entriesReady(QList<SubtitleEntry>)` batches, not per cue.
- **Runtime & model provisioning** — `src/backendcatalog.cpp` + `src/backendinstaller.cpp` + `src/modelcatalog.cpp` + `src/localmodelmanager.cpp`. Runtime packages are pinned to the C-ABI the bridge is compiled against (v0.5.1, hardcoded in `backendcatalog.cpp` / `backendinstaller.cpp`) and install under `engines/transcribe.cpp/<variant>/` identified by a `transcribe.dll` manifest. The app bundles the official `catalog.db` (Qt SQL); downloads resolve Hugging Face LFS SHA-256/size first and fail closed on mismatch. Keep the `modelRoot` layout and the pin in sync with `tools/transcribe_runner.cpp`.
- **Subtitle document & edit state** — `src/subtitlemodel.cpp` + `src/subtitleeditor.cpp`: entries, style, SRT/VTT/TXT import/export, snapshot undo/redo. Every mutator records history; `beginTimelineEdit()` collapses a gesture into one undo step. Preserve timecode math (integral ms) and undo capture ordering.
- **Correction / learning loop** — edits committed in `subtitleeditor.cpp` call `LearnedTerms::recordObservation(old, new)` → `src/learnedterms.cpp`; repeated pairs auto-promote (threshold) into the shared glossary (`src/glossary.cpp`, `{term, replacement}` JSON), applied via `applyToText` on SRT load and folded back into ASR prompts. Preserve the trigger and threshold; the recognizer and editor must stay consistent.
- **Network LLM / update checkers** — `src/translationengine.cpp`, `src/subtitlecorrectionengine.cpp` (worker-in-QThread HTTP for OpenAI/Anthropic/Ollama/Gemini) and `src/appupdatechecker.cpp`. All enforce the SecurityPolicy redirect allowlist and redact secrets from surfaced errors. Keep network behind explicit user action; only translation/correction/update checks may touch the network.

## Patterns and conventions

- **Worker-in-QThread container**: TranscriptionEngine, TranslationEngine, SubtitleCorrectionEngine, FFmpegExporter all share one shape — owning UI-thread object holds `QPointer<QThread>` + worker + `bool m_busy`; callers start only when `!isBusy()`; `finished` clears busy, quits the thread, `deleteLater`s both. Follow it for every long job.
- **Out-of-process ASR contract**: `tools/transcribe_runner.cpp` loads the installed `transcribe.dll` via `QLibrary`, calls the official C API, emits one compact JSON object per input file. `TranscriptionEngine` passes `--runtime-dir -m --batch --batch-jsonl --backend --language --threads --prompt --vocabulary-file`; `src/transcribeprotocol.cpp` owns parsing. Keep the runner ABI-compatible with the pinned runtime.
- **Errors across the boundary**: workers report `progressChanged(int pct /*negative = indeterminate*/, QString msg)`, `warning`, `finished(bool ok, QString error)`. Cross threads only via signals; localize user text with `tr()`; truncate large runtime stderr.
- **Build glob**: `file(GLOB src/*.cpp src/*.h)` — drop a new `.cpp`/`.h` pair into `src/` and it builds. Logic in `.cpp`; small value structs in `.h`.
- **Persisted stores**: JSON stores (glossary, learned terms) use `{load, save, filePath}` and resolve to `config/…` next to the exe (portable) or `QStandardPaths::AppConfigLocation`. Model/runtime manifests live in the model/engine roots; the catalog cache is separate.
- **Style**: identifiers/comments in English; user-facing strings via `tr()`; timecodes are integral `qint64` ms, formatted to SRT/VTT only at the import/export boundary; `QDir::fromNativeSeparators` / `QDir(x).filePath` instead of manual `\` splicing; subprocess args as one `QStringList` to `QProcess::start`. Everything compiles under MSVC `/utf-8`.
- **Translations**: add new source strings to both `.ts` files; `qt_add_lrelease` compiles them into the `/i18n` resource. `scripts/check_i18n.ps1` must stay green.

## Working agreements

- UI/UX direction (Apple-style, single blue accent, no WebEngine) is documented in `docs/APPLE_DESIGN.md` — read it before touching theme/styling code (`src/theme.qss`, `src/uitheme.*`, `src/popuppolish.*`, `src/springanimation.*`, `src/stackanimator.*`).
- The working tree often carries uncommitted in-flight UI work; check `git status`/`git diff` before editing files that look recently modified, and don't revert what you didn't change.
- Add focused Qt Test cases when changing parsing, segmentation, persistence or UI page wiring. Do not add lint/formatter config without an explicit request.
- Verify with `ctest` before claiming done; for engine changes, also exercise the actual runtime path (install a runtime from the Models page) when feasible.
- Security guards, the runtime version pin, and the pinned download URLs/SHA-256 flow are deliberate — do not weaken them to make a test pass.
- Prefer the narrowest complete fix; check ripple effects into export, glossary, persistence and undo before finishing.
- Avoid new external dependencies; if one is unavoidable, say why.
- Docs in `docs/` (BUILD_FROM_SOURCE.md, MAKE_PORTABLE.md) may lag the scripts — trust the scripts/CMake when they disagree.

## Next-phase plan: macOS ARM (Apple Silicon) port

Phased roadmap to add macOS `arm64` support alongside the existing Windows build (keeping Windows regression-free at every phase).

- **Pre-work decisions**:
  - **Runtime delivery**: decide between (A, recommended) bundling `libtranscribe.dylib` + Metal backend inside `YumuStudio.app/Contents/Frameworks/transcribe/` during CI packaging (with optional in-app download override) to avoid Hardened Runtime library-validation issues, vs (B) runtime download from the Models page (requiring verified `macos-arm64-metal.tar.gz` URL/SHA-256 matching the pinned `transcribe.h` ABI and `com.apple.security.cs.disable-library-validation`).
  - **Signing**: ad-hoc signing for dev/testing vs Apple Developer ID codesign + notarization.
- **Phase 1 — Cross-platform CMake + `transcribe.cpp` Metal backend (core functional)**:
  - `CMakeLists.txt`: guard `yumu-updater` (`shell32`/`user32`) under `if(WIN32)`; configure `MACOSX_BUNDLE` for `YumuStudio` on `APPLE` and place `yumu-transcribe` inside `Contents/MacOS/`.
  - `tests/CMakeLists.txt`: guard MSVC-only `/utf-8 /Zc:__cplusplus` under `if(MSVC)`, guard `tst_appupdate`'s `yumu-updater` dependency under `if(WIN32)`, and use macOS library path env (`DYLD_LIBRARY_PATH`/rpath) instead of Windows `PATH`.
  - `src/backendcatalog.cpp` + `src/backendinstaller.cpp`: add platform helpers for `transcribe.dll` vs `libtranscribe.dylib` and `yumu-transcribe.exe` vs `yumu-transcribe`; expose `macos-arm64-metal` variant (and/or bundled Frameworks runtime) under `#ifdef Q_OS_MACOS`; set `:`-separated `DYLD_LIBRARY_PATH` in `applyProcessEnvironment()`; handle `.dylib` symlinks in `BackendInstaller::finalize()`.
  - `tools/transcribe_runner.cpp`: load `libtranscribe.dylib` on macOS and map `--backend metal` → `TRANSCRIBE_BACKEND_METAL`.
  - `src/transcriptionengine.cpp`: check platform library filename before launch; implement POSIX `kill()` in `killChildProcess()` under `#ifdef Q_OS_UNIX`.
  - `src/modelmanagerpage.cpp` + `i18n/yumu_en.ts` + `i18n/yumu_zh_TW.ts`: show `Auto` / `Apple Metal` / `CPU` on macOS instead of Vulkan / NVIDIA CUDA, keeping `scripts/check_i18n.ps1` green.
  - `src/securitypolicy.h`: canonicalize `safeRoots` in `isSafeTempRoot()` so macOS `/var` → `/private/var` symlinks do not falsely fail validation.
  - `src/appconfig.cpp` + `src/settingsdialog.cpp`: drop hardcoded `.exe` suffixes/filters on macOS and resolve bundled `Contents/MacOS/ffmpeg` (falling back to `PATH` / Homebrew).
- **Phase 2 — Media preview, export & macOS system integration**:
  - `src/main.cpp` + `src/videopreview.cpp`: use `QT_FFMPEG_DECODING_HW_DEVICE_TYPES=videotoolbox` on macOS and update HW decode status text / error matching.
  - `src/hardwareprobe.cpp`: implement `#ifdef Q_OS_MACOS` detection via `sysctlbyname` (`hw.memsize`, `machdep.cpu.brand_string`) and Apple Silicon Metal availability.
  - `src/mainwindow.cpp` + `src/stackanimator.cpp`: add macOS sleep prevention (`IOPMAssertionCreateWithName` or scoped `caffeinate`) and check Reduce Motion / animation defaults.
  - `src/theme.qss` + `src/yumutooltip.cpp`: add `-apple-system`, `"PingFang TC"`, `"SF Pro Text"` font fallbacks; optionally expose `h264_videotoolbox` / `hevc_videotoolbox` in `src/exportdialog.cpp` + `src/ffmpegexporter.cpp`.
- **Phase 3 — Secret storage & app updates**:
  - `src/appconfig.cpp`: add macOS Keychain secret protection (`keychain:` prefix, parallel to `dpapi:`) so API keys are not stored in plaintext in `settings.ini`.
  - `src/appupdatechecker.cpp` + `src/appupdateinstaller.cpp`: match `.dmg` / `macos-arm64.zip` release assets on macOS and open the SHA-256-verified `.dmg` (or release page) instead of running a Windows self-replacing helper.
- **Phase 4 — GitHub Actions CI & `.dmg` packaging**:
  - Add `.github/workflows/build-macos-arm64.yml` on `macos-15`/`macos-14` (arm64): install Qt 6, configure & build Release, run `ctest --output-on-failure`, bundle arm64 `ffmpeg` (and `libtranscribe.dylib` if option A), run `macdeployqt`, codesign (ad-hoc or Developer ID + `notarytool`), and package `YumuStudio-<VERSION>-macos-arm64.dmg` + `.sha256`.
