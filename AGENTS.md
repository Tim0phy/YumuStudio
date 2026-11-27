<!-- agents-md-generator: v1; doc-type: single_repo -->

# AGENTS.md

## 1. Overview

Yumu Studio is a Windows Qt 6 desktop application for transcribing media into editable subtitles and exporting video with burned-in subtitle styles, in Traditional Chinese. ASR uses the official transcribe.cpp GGUF runtime through an out-of-process bridge (`yumu-transcribe.exe`); there is no Python runtime and no direct link to the pre-1.0 native ABI. Translation and AI correction remain optional network features.

## 2. Ownership Map

### Stable Ownership Boundaries

- **App bootstrap & path/config root**: Start in `src/main.cpp` + `src/appconfig.cpp` to change startup, path/config plumbing, portable detection (`portable.flag`/`portable.ini` beside the exe), FFmpeg/runtime lookup, DPAPI-protected keys, or the app-wide proxy. `AppPaths` and `TranscriptionSettings` are the only persisted transcription roots; do not reintroduce duplicated model/runner paths. Preserve the `Whisper` → `Transcription` migration and the `dpapi:` secret upgrade-on-load.
- **External subprocess & media-input safety frontier**: Any code that invokes FFmpeg or a downloaded runtime must pass the input, temp root and prompt through `SecurityPolicy` before launching. `isSafeMediaInputPath` gates every FFmpeg `-i` (transcriptionengine, ffmpegexporter, audiopeaks, cutdetector), `isSafeTempRoot` gates custom temp dirs, and `sanitizePrompt` runs before any ASR prompt. Keep these header-only guards at each call site; never skip them for a "known good" path.
- **Transcription orchestration**: Start in `src/transcriptionengine.cpp` (`TranscriptionWorker::run`) when changing recognition. It owns the worker-in-`QThread` job: private `QTemporaryDir`, 16 kHz mono WAV extraction, speech-region selection, JSONL batch to `yumu-transcribe.exe`, timestamp mapping, cancellation/taskkill, and 120-minute timeout. Native timestamp models run the whole media (or cap-sized regions); models without timestamps are segmented and mapped back to source time. Emit `entriesReady(QList<SubtitleEntry>)` so the UI appends a batch, not per-cue.
- **Runtime & model provisioning**: Start in `src/backendcatalog.cpp` + `src/backendinstaller.cpp` + `src/modelcatalog.cpp` + `src/localmodelmanager.cpp`. Runtime packages are pinned to the C-ABI version compiled into `yumu-transcribe.exe` (v0.5.1), installed under `engines/transcribe.cpp/<variant>/`, and identified by a `transcribe.dll` manifest. The app bundles the official `catalog.db`; `ModelCatalog` reads it through Qt SQL. Model downloads resolve Hugging Face LFS SHA-256 and size before download, then fail closed on verification. Preserve these checks and the `modelRoot` layout; verify by installing a runtime and downloading/removing a model.
- **Subtitle document & edit state**: Start in `src/subtitlemodel.cpp` (with `src/subtitleeditor.cpp`) when changing subtitle data or editing. `SubtitleModel` owns entries, style, indices, SRT/VTT/TXT import/export, and snapshot-based undo/redo where every mutator records history and `beginTimelineEdit()` collapses a gesture into one undo step. Preserve timecode math and undo capture ordering; verify through editor edits, undo/redo, and re-export.
- **Correction/dictionary learning loop**: Start where edits are committed — `src/subtitleeditor.cpp` calls `LearnedTerms::recordObservation(old,new)` on each text/translation edit — feeding `src/learnedterms.cpp`; repeated pairs `autoPromote(threshold)` into the shared glossary JSON. `src/glossary.cpp` (`term`+`replacement`) is then applied via `applyToText` when an SRT is loaded and folded back into ASR prompts, so the recognizer and the editor stay consistent. Preserve the observation triggers and threshold; verify that auto-promoted terms influence a follow-up recognition.
- **Network LLM / update checkers**: Start in `src/translationengine.cpp` and `src/subtitlecorrectionengine.cpp` (Worker-in-QThread HTTP consumers for OpenAI/Anthropic/Ollama/Gemini) and `src/appupdatechecker.cpp` (a plain async `QObject` release-feed check). They all enforce the SecurityPolicy redirect allowlist and redact secrets from surfaced errors. Preserve the proxy-through-app-settings behavior and per-index/per-entry progress; verify against a mock or unreachable endpoint that errors stay sanitized and the UI thread is never blocked.

## 3. Core Behaviors & Patterns

- **Engine container pattern (Worker-in-QThread)**: TranscriptionEngine, SubtitleCorrectionEngine, TranslationEngine and FFmpegExporter share one shape: an owning UI-thread object holds `QPointer<QThread>` + worker and `bool m_busy`; the start method creates the thread, moves the worker in, hooks `started`→worker slot, and the `finished` connection clears `m_busy`, quits the thread and `deleteLater`s both. Callers start only when `isBusy()` is false. Follow this for every long job.
- **Out-of-process ASR contract**: `yumu-transcribe.exe` loads the installed `transcribe.dll` with `QLibrary`, calls the official C API, and emits one compact JSON object per input file. `TranscriptionEngine` passes `--runtime-dir`, `-m`, `--batch`, `--batch-jsonl`, `--backend`, `--language`, `--threads`, `--prompt` and `--vocabulary-file`; `TranscribeProtocol` owns parsing. Keep `tools/transcribe_runner.cpp` ABI-compatible with the pinned runtime package.
- **Per-job temp hygiene**: A transcription/export job runs inside one `QTemporaryDir` under the verified temp root; WAV/chunk/batch files are removed with the job directory, and every error path emits `finished`. A custom temp root is honored only when `isSafeTempRoot` passes; never assume file presence between stages.
- **Error surfacing across the worker boundary**: Workers report `progressChanged` (negative means indeterminate), `entriesReady`, `warning` and `finished(bool,QString)`. Cross thread boundaries only through signals; localize user text with `tr()` and truncate large runtime stderr.
- **State flows through signals, not shared mutation**: `entriesReady` is appended with `SubtitleModel::appendEntries` (one `entriesChanged` per batch), glossary is loaded once per job, and all editing routes through `SubtitleModel` mutators so undo snapshots remain ordered.

## 4. Conventions

- **Async API shape**: async objects expose their own `(int pct, const QString &msg)` for progress and `finished(bool ok, const QString &error)`; heavy `Worker` classes live inside the owning `.cpp`, are `moveToThread`ed, and never run UI-thread code.
- **File pairing mirrors the build glob**: CMake adds every new file via `file(GLOB src/*.cpp src/*.h)` — drop a `.cpp`/`.h` pair into `src/` and it builds; keep logic in `.cpp`, small value structs and classes in the `.h`.
- **Security code stays centralized**: `SecurityPolicy` is a stateless, re-entrant header-only namespace; reuse `isSafeMediaInputPath`/`isSafeTempRoot`/`sanitizePrompt`/download-guards rather than re-implementing path or symlink checks per caller.
- **Persisted stores**: JSON data (glossary, learned terms) uses `{load,save,filePath}` and resolves to `config/…` (portable) or `QStandardPaths::AppConfigLocation` (installed). Model/runtime manifests live in the model/engine roots; catalog cache is separate.
- **Encoding, translations and UI domain**: identifiers/comments stay English while user-facing strings use `tr()`. Runtime translations live in `i18n/yumu_en.ts` and `i18n/yumu_zh_TW.ts`, compiled to resource `.qm` by CMake. Add a source string to both TS files rather than adding a C++ translation map. Files compile under MSVC `/utf-8`; never alter embedded QSS encoding.
- **Path handling**: use `QDir::fromNativeSeparators`/`toNativeSeparators` and `QDir(X).filePath`, never manual `\` splicing; build subprocess args as one `QStringList` and pass it to `QProcess::start`.
- **Timecodes**: an entry's timeline position is integral `qint64` milliseconds, formatted to SRT/VTT only at the export/parse boundary; keep comparison and shifting math integral rather than stringly.
- **MSVC raw strings**: the tree compiles all sources with `/utf-8` and `R"(…)"` raw strings are fine on current MSVC for pure-ASCII content; if you must embed CJK in a raw string literal, confirm it on the target 2022 toolchain first.

## 5. Working Agreements

- Respond in the user's preferred language; infer from context otherwise (source mixes English identifiers with Traditional-Chinese UI strings and `zh` default; keep technical terms in English and never alter or translate code or fenced blocks).
- The project has a minimal Qt Test suite under `tests/`; add focused tests when changing parsing, segmentation, persistence or UI page wiring. Do not add lint/formatter config without an explicit request.
- Before editing, build context across related usages, flows, and consumers; search for other use of the same function/module.
- Fix the underlying cause, not only the symptom; inspect affected flows and shared abstractions and choose the narrowest complete change that resolves the root issue.
- Check side effects at behavior/API boundaries — a subtitle or engine change often ripples into export, glossary, and persistence; report impact and compatibility risks.
- Ask actively when scope, behavior, or tradeoff decisions are needed rather than guessing.
- New functions/modules stay small, single-purpose, and colocated with the feature they serve.
- Avoid new external dependencies unless necessary; when you do add one, briefly explain why.
