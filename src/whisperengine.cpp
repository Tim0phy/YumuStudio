#include "whisperengine.h"
#include "appconfig.h"
#include "backendcatalog.h"
#include "glossary.h"
#include "securitypolicy.h"
#include <QProcess>
#include <QProcessEnvironment>
#include <QFile>
#include <QDir>
#include <QStandardPaths>
#include <QThread>
#include <QCoreApplication>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <atomic>

namespace {

// Publishes the running child's PID so WhisperEngine::stop()/the destructor can
// taskkill the whole child tree, and ALWAYS clears it again on scope exit: a stale
// PID would make a later stop kill whatever process reused that number.
class ChildProcessIdGuard {
public:
    explicit ChildProcessIdGuard(std::shared_ptr<std::atomic<qint64>> slot) : m_slot(slot) {}
    ~ChildProcessIdGuard() { clear(); }

    void publish(qint64 pid) const {
        if (m_slot) m_slot->store(pid, std::memory_order_relaxed);
    }
    void clear() const {
        if (m_slot) m_slot->store(0, std::memory_order_relaxed);
    }

private:
    // Held by shared_ptr, not by raw pointer: this guard lives inside the worker,
    // which may outlive the engine once a teardown detaches it.
    std::shared_ptr<std::atomic<qint64>> m_slot;
};

QString etaText(qint64 seconds)
{
    seconds = qMax<qint64>(0, seconds);
    return QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0'));
}

// The resident runner prefixes its protocol lines; anything else on stdout is
// native-runtime noise and must never be treated as an event.
QByteArray eventPayload(const QByteArray &line)
{
    static const QByteArray prefix = QByteArrayLiteral("YUMU_EVENT:");
    return line.startsWith(prefix) ? line.mid(prefix.size()) : QByteArray();
}

} // namespace

static bool extractWav(const QString &videoPath,
                       const QString &wavPath,
                       const QString &ffmpegExe,
                       QString       &errOut,
                       std::shared_ptr<std::atomic<qint64>> childProcessId = nullptr)
{
    if (!SecurityPolicy::isSafeMediaInputPath(videoPath)) {
        errOut = QObject::tr("Invalid or unsafe media input path: %1").arg(videoPath);
        return false;
    }
    ChildProcessIdGuard childGuard(childProcessId);
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(ffmpegExe, {"-y","-i",videoPath,
                        "-ar","16000","-ac","1","-sample_fmt","s16",
                        "-f","wav", wavPath});
    if (!p.waitForStarted(10000)) {
        errOut = "Could not start FFmpeg: " + p.errorString();
        return false;
    }
    // Publish the PID so "Stop" can tear down the extraction child too.
    childGuard.publish(static_cast<qint64>(p.processId()));
    if (!p.waitForFinished(300000)) {
        p.kill();
        p.waitForFinished(5000);
        errOut="FFmpeg timed out while extracting audio.";
        return false;
    }
    childGuard.clear();
    errOut = QString::fromUtf8(p.readAll());
    if (p.exitCode() != 0) {
        if (errOut.isEmpty()) errOut = "FFmpeg exited with code " + QString::number(p.exitCode());
        return false;
    }
    if (!QFileInfo(wavPath).isFile() || QFileInfo(wavPath).size() <= 44) {
        if (errOut.isEmpty()) errOut = "FFmpeg did not create a valid WAV file.";
        return false;
    }
    return true;
}

static qint64 srtTimeToMs(const QString &t) {
    auto c = t.trimmed().split(':');
    if (c.size()<3) return 0;
    auto s = c[2].split(',');
    return qint64(c[0].toInt())*3600000+c[1].toInt()*60000
          +s[0].toInt()*1000+(s.size()>1?s[1].toInt():0);
}

// Custom free-text prompt first, glossary natural sentence (rare words last)
// appended: matches OpenAI initial-prompt guidance either way. Empty when
// neither is set (previous behaviour, no --prompt flag at all).
static QString combinedPrompt(const WhisperParams &params) {
    QStringList parts;
    const QString custom = params.customPrompt.trimmed();
    if (!custom.isEmpty()) parts << custom;
    const QList<GlossaryEntry> glossary = params.useGlossary ? Glossary::load() : QList<GlossaryEntry>{};
    if (!glossary.isEmpty()) {
        // 自然句提示詞：符合 OpenAI 建議，稀有詞置尾，輕量 H-PRM 已做 top-30 截斷（224 token 限制）
        const QString gp = Glossary::hotwordPromptNatural(glossary, 30);
        if (!gp.isEmpty()) parts << gp;
    }
    return parts.join(QStringLiteral(" "));
}

// Locate the local ASR runner script bundled beside the application, falling
// back to the provisioned Python runtime directory last.
static QString findAsrScript(const bool runtimeReady)
{
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir(appDir).filePath("scripts/local_asr_runner.py"),
        QDir(appDir).filePath("local_asr_runner.py"),
        QDir(appDir).filePath("../scripts/local_asr_runner.py"),
    };
    for (const QString &c : candidates)
        if (QFile::exists(c)) return c;
    if (runtimeReady) {
        const QString inRuntime = QDir(BackendCatalog::pythonRoot()).filePath("local_asr_runner.py");
        if (QFile::exists(inRuntime)) return inRuntime;
    }
    return {};
}

// ─── WhisperWorker ────────────────────────────────────────────────────────────
// One persistent worker thread for the engine's lifetime. The transcribe.cpp
// service child stays warm between jobs, so a second video skips Python start-up
// and the GGUF load; an idle timer shuts it down again to release VRAM/RSS.
class WhisperWorker : public QObject {
    Q_OBJECT
public:
    // Shared with the worker: the worker keeps its own reference, so a teardown
    // that detaches a still-running worker cannot leave it writing into freed
    // memory (both atomics outlive this engine).
    std::shared_ptr<std::atomic<qint64>> childProcessId;
    // Owned by WhisperEngine; read here so a user "Stop" is honoured while a child
    // process is still running instead of waiting for the 120-minute ceiling.
    std::shared_ptr<std::atomic<bool>> stopRequested;

    bool cancelRequested() const {
        return stopRequested && stopRequested->load(std::memory_order_relaxed);
    }

    // Never let the resident child outlive its owner: a still-running QProcess
    // member would be destroyed with the worker (Qt aborts the process).
    ~WhisperWorker() override { stopService(); }

signals:
    void progressChanged(int pct, const QString &msg);
    void segmentReady(SubtitleEntry entry);
    void warning(const QString &msg);
    void finished(bool ok, const QString &error);

public slots:
    void startJob(const QString &videoPath, const WhisperParams &params, const QString &ffmpegPath) {
        if (m_idleTimer) m_idleTimer->stop();
        // Re-arm the idle reaper on every exit path (including early failures) so
        // a service left warm by a previous job can never sit in VRAM forever.
        struct IdleRearmer {
            WhisperWorker *worker;
            ~IdleRearmer() { worker->armIdle(); }
        } idleRearmer{this};

        WhisperParams job = params;
        job.customPrompt = SecurityPolicy::sanitizePrompt(job.customPrompt);
        m_glossary = job.useGlossary ? Glossary::load() : QList<GlossaryEntry>{};
        m_sequence = 0;

        const QFileInfo modelInfo(job.modelPath);
        if (job.modelPath.trimmed().isEmpty() || !modelInfo.isFile()) {
            emit finished(false, tr("Model file is missing or invalid: %1").arg(job.modelPath));
            return;
        }

        const bool runtimeReady = BackendCatalog::isInstalled("transcribe.cpp", "auto");
        const bool manualRunner = !runtimeReady
                                  && !job.runnerPath.trimmed().isEmpty()
                                  && QFileInfo(job.runnerPath).isFile()
                                  && job.runnerPath != BackendCatalog::pythonExecutable();
        if (!runtimeReady && !manualRunner) {
            emit finished(false, tr("The transcribe.cpp runtime is not installed. Open Settings → Engines and install it."));
            return;
        }

        const QString ff = ffmpegPath.isEmpty() ? "ffmpeg" : ffmpegPath;
        const auto &system = AppConfig::instance().system;
        QString tempRoot = system.useCustomTemp && !system.tempPath.trimmed().isEmpty()
            ? system.tempPath.trimmed()
            : QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/yumu_studio";
        // SECURITY: a user-controlled temp root must be in a known-safe location;
        // otherwise fall back to the system temp directory.
        if (system.useCustomTemp && !SecurityPolicy::isSafeTempRoot(tempRoot)) {
            emit warning(tr("Custom temp path is not in a safe location; using system temp instead."));
            tempRoot = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/yumu_studio";
        }
        if (!QDir().mkpath(tempRoot)) {
            emit finished(false, tr("Cannot create temporary directory: %1").arg(tempRoot));
            return;
        }
        QTemporaryDir jobDir(QDir(tempRoot).filePath("job-XXXXXX"));
        if (!jobDir.isValid()) {
            emit finished(false, tr("Cannot create a private temporary job directory under: %1").arg(tempRoot));
            return;
        }
        const QString wavPath = QDir(jobDir.path()).filePath("audio.wav");
        const QString outPath = QDir(jobDir.path()).filePath("output.srt");

        emit progressChanged(5, tr("Extracting audio..."));
        QString ffErr;
        if (!extractWav(videoPath, wavPath, ff, ffErr, childProcessId)) {
            if (cancelRequested()) {
                emit finished(false, tr("已由使用者停止轉寫。"));
                return;
            }
            emit finished(false,
                tr("FFmpeg failed to extract audio.\n\n"
                   "Tip: Set FFmpeg path in Settings → Paths.\n\n") + ffErr.left(400));
            return;
        }

        emit progressChanged(18, tr("Running transcribe.cpp..."));
        const bool canServe = runtimeReady
                              && !BackendCatalog::pythonExecutable().isEmpty()
                              && !findAsrScript(true).isEmpty();
        if (canServe && ensureService()) {
            if (runServed(wavPath, job)) {
                QFile::remove(wavPath);
                return;
            }
        }
        runOneShot(wavPath, job, outPath, runtimeReady);
        QFile::remove(wavPath);
    }

    // Frees the resident model/process after the job inactivity window. Safe to
    // call through a queued invocation while idle.
    void shutdownService() { stopService(); }

private:
    void runOneShot(const QString &wavPath, const WhisperParams &params,
                    const QString &outPath, const bool runtimeReady) {
        const QString runnerExec = runtimeReady
            ? BackendCatalog::pythonExecutable()
            : params.runnerPath.trimmed();
        if (runnerExec.isEmpty() || !QFileInfo::exists(runnerExec)) {
            emit finished(false, tr("The Python runner is missing. Reinstall the transcribe.cpp runtime."));
            return;
        }

        QProcess runner;
        runner.setProcessChannelMode(QProcess::MergedChannels);
        QStringList runnerArgs;
        const QString runnerName = QFileInfo(runnerExec).fileName().toLower();
        if (runnerName == "python.exe" || runnerName == "python3.exe" || runnerName == "python") {
            QProcess probe;
            probe.setProcessChannelMode(QProcess::MergedChannels);
            probe.start(runnerExec, {"-c", "import sys; print(sys.version)"});
            if (!probe.waitForStarted(10000) || !probe.waitForFinished(10000)
                || probe.exitCode() != 0) {
                emit finished(false, tr("The configured Python runner cannot start. Reinstall the transcribe.cpp runtime or select a working Python executable in Settings."));
                return;
            }
            const QString script = findAsrScript(runtimeReady);
            if (script.isEmpty()) {
                emit finished(false, tr("Local ASR runner script is missing. Reinstall Yumu Studio or copy scripts/local_asr_runner.py beside the application."));
                return;
            }
            runnerArgs << script;
        }
        runnerArgs << QStringLiteral("transcribe.cpp") << params.modelPath << wavPath << outPath
                   << params.language
                   << (params.computeDevice.isEmpty() ? QStringLiteral("auto") : params.computeDevice)
                   << (params.precision.isEmpty() ? QStringLiteral("auto") : params.precision);
        if (!m_glossary.isEmpty())
            runnerArgs << Glossary::filePath();

        if (runtimeReady)
            BackendCatalog::applyProcessEnvironment(runner);
        {
            QProcessEnvironment procEnv = runner.processEnvironment();
            if (procEnv.isEmpty())
                procEnv = QProcessEnvironment::systemEnvironment();
            const QString prompt = SecurityPolicy::sanitizePrompt(combinedPrompt(params));
            if (!prompt.isEmpty())
                procEnv.insert(QStringLiteral("YUMU_ASR_PROMPT"), prompt);
            procEnv.insert(QStringLiteral("YUMU_ASR_THREADS"), QString::number(qMax(1, params.threads)));
            if (params.translate)
                procEnv.insert(QStringLiteral("YUMU_ASR_TRANSLATE"), QStringLiteral("1"));
            runner.setProcessEnvironment(procEnv);
        }

        ChildProcessIdGuard childGuard(childProcessId);
        runner.start(runnerExec, runnerArgs);
        if (!runner.waitForStarted(10000)) {
            emit finished(false, tr("Could not start local ASR runner.\nExecutable: %1\nError: %2")
                .arg(runnerExec, runner.errorString()));
            return;
        }
        childGuard.publish(static_cast<qint64>(runner.processId()));
        // Poll instead of a single long wait so "Stop" takes effect immediately.
        // Both cancel paths count: the owner's stop() flag and the interruption
        // request its bounded teardown sets.
        QElapsedTimer runnerTimer;
        runnerTimer.start();
        while (!runner.waitForFinished(800)) {
            if (cancelRequested() || QThread::currentThread()->isInterruptionRequested()) {
                runner.kill();
                runner.waitForFinished(5000);
                emit finished(false, tr("已由使用者停止轉寫。"));
                return;
            }
            if (runnerTimer.elapsed() > 120 * 60 * 1000) {
                runner.kill();
                runner.waitForFinished(5000);
                emit finished(false, tr("transcribe.cpp runner timed out after 120 minutes."));
                return;
            }
        }
        childGuard.clear();
        const QString runnerOutput = QString::fromUtf8(runner.readAll());
        if (runner.exitCode() != 0) {
            const QString detail = runnerOutput.isEmpty() ? runner.errorString() : runnerOutput;
            emit finished(false, tr("transcribe.cpp runner failed (exit code %1).\n\n%2\n\nModel: %3")
                .arg(runner.exitCode()).arg(detail.left(4000), params.modelPath));
            return;
        }
        // Surface non-fatal warnings, e.g. the GPU backend falling back to CPU.
        for (const QString &line : runnerOutput.split('\n')) {
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith(QLatin1String("YUMU_WARNING:"))) {
                QString msg = trimmed.mid(QStringLiteral("YUMU_WARNING:").size()).trimmed();
                if (!msg.isEmpty()) emit warning(msg.left(1000));
                break;
            }
        }
        if (!QFile::exists(outPath)) {
            emit finished(false, tr("Runner completed but did not create an SRT file."));
            return;
        }
        QFile out(outPath);
        if (out.open(QIODevice::ReadOnly | QIODevice::Text)) {
            parseSRT(QString::fromUtf8(out.readAll()));
            out.close();
        }
        emit progressChanged(100, tr("Recognition complete"));
        emit finished(true, {});
    }

    // ── Resident service ─────────────────────────────────────────────────────
    bool ensureService() {
        if (m_serveReady && m_runner && m_runner->state() == QProcess::Running) return true;
        stopService();
        // Created on this worker thread (never in the constructor): a QProcess
        // member would keep the UI thread's affinity after moveToThread().
        if (!m_runner) m_runner = new QProcess(this);

        const QString script = findAsrScript(true);
        const QString python = BackendCatalog::pythonExecutable();
        if (script.isEmpty() || python.isEmpty()) return false;

        BackendCatalog::applyProcessEnvironment(*m_runner);
        m_runner->setProcessChannelMode(QProcess::SeparateChannels);
        m_runner->setProgram(python);
        m_runner->setArguments({script, QStringLiteral("--serve")});
        m_runner->start();
        if (!m_runner->waitForStarted(15000)) return false;

        if (childProcessId)
            childProcessId->store(static_cast<qint64>(m_runner->processId()), std::memory_order_relaxed);

        QElapsedTimer handshake;
        handshake.start();
        QByteArray rx;
        while (handshake.elapsed() < 15000) {
            if (m_runner->state() == QProcess::NotRunning) break;
            if (!m_runner->waitForReadyRead(500)) continue;
            rx += m_runner->readAllStandardOutput();
            int nl;
            while ((nl = rx.indexOf('\n')) >= 0) {
                const QByteArray line = rx.left(nl).trimmed();
                rx.remove(0, nl + 1);
                if (line.isEmpty()) continue;
                const QByteArray payload = eventPayload(line);
                if (payload.isEmpty()) continue;
                const QJsonObject hello = QJsonDocument::fromJson(payload).object();
                if (hello.value("op").toString() == QLatin1String("ready")
                    && hello.value("proto").toInt() == 1) {
                    m_serveReady = true;
                    m_runner->readAllStandardError(); // drop start-up noise
                    return true;
                }
            }
        }
        stopService();
        return false;
    }

    bool sendOp(const QJsonObject &request) {
        if (!m_runner || m_runner->state() != QProcess::Running) return false;
        const QByteArray payload = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
        if (m_runner->write(payload) != payload.size()) return false;
        return m_runner->waitForBytesWritten(3000);
    }

    // Returns true when the request was accepted (finished() has been emitted).
    bool runServed(const QString &wavPath, const WhisperParams &params) {
        QJsonObject request;
        request.insert(QStringLiteral("op"), QStringLiteral("transcribe"));
        request.insert(QStringLiteral("model"), params.modelPath);
        request.insert(QStringLiteral("wav"), wavPath);
        request.insert(QStringLiteral("language"), params.language);
        request.insert(QStringLiteral("device"),
                       params.computeDevice.isEmpty() ? QStringLiteral("auto") : params.computeDevice);
        request.insert(QStringLiteral("threads"), qMax(1, params.threads));
        request.insert(QStringLiteral("translate"), params.translate);
        const QString prompt = SecurityPolicy::sanitizePrompt(combinedPrompt(params));
        if (!prompt.isEmpty()) request.insert(QStringLiteral("prompt"), prompt);
        if (!m_glossary.isEmpty())
            request.insert(QStringLiteral("glossary"), Glossary::filePath());

        if (!sendOp(request)) return false;
        if (childProcessId)
            childProcessId->store(static_cast<qint64>(m_runner->processId()), std::memory_order_relaxed);
        m_rx.clear();

        QElapsedTimer timer;
        timer.start();
        bool done = false;
        QString error;
        while (!done) {
            if (cancelRequested() || QThread::currentThread()->isInterruptionRequested()) {
                stopService();
                emit finished(false, tr("已由使用者停止轉寫。"));
                return true;
            }
            if (timer.elapsed() > 120LL * 60 * 1000) {
                stopService();
                emit finished(false, tr("transcribe.cpp runner timed out after 120 minutes."));
                return true;
            }
            if (!m_runner->waitForReadyRead(250)) {
                if (m_runner->state() == QProcess::NotRunning) {
                    // The child died between events (AV, OOM, manual kill). The
                    // next job restarts it; never report a half-written result.
                    const QString detail = QString::fromUtf8(m_runner->readAllStandardError()).trimmed();
                    m_serveReady = false;
                    if (childProcessId) childProcessId->store(0, std::memory_order_relaxed);
                    emit finished(false,
                        tr("transcribe.cpp 服務意外結束，下次轉寫會自動重新啟動。")
                        + (detail.isEmpty() ? QString() : QStringLiteral("\n") + detail.right(800)));
                    return true;
                }
                continue;
            }
            m_rx += m_runner->readAllStandardOutput();
            int nl;
            while ((nl = m_rx.indexOf('\n')) >= 0) {
                const QByteArray line = m_rx.left(nl).trimmed();
                m_rx.remove(0, nl + 1);
                const QByteArray payload = eventPayload(line);
                if (!payload.isEmpty()) handleEvent(payload, &done, &error);
            }
        }

        const QString stderrText = QString::fromUtf8(m_runner->readAllStandardError());
        for (const QString &line : stderrText.split('\n')) {
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith(QLatin1String("YUMU_WARNING:"))) {
                const QString msg = trimmed.mid(QStringLiteral("YUMU_WARNING:").size()).trimmed();
                if (!msg.isEmpty()) emit warning(msg.left(1000));
                break;
            }
        }
        if (error.isEmpty())
            emit progressChanged(100, tr("Recognition complete"));
        emit finished(error.isEmpty(), error);
        return true;
    }

    void handleEvent(const QByteArray &line, bool *done, QString *error) {
        const QJsonObject event = QJsonDocument::fromJson(line).object();
        const QString op = event.value(QStringLiteral("op")).toString();
        if (op == QLatin1String("seg")) {
            SubtitleEntry entry;
            entry.index  = ++m_sequence;
            entry.startMs = qint64(event.value(QStringLiteral("t0")).toDouble());
            entry.endMs   = qMax(entry.startMs + 1,
                                 qint64(event.value(QStringLiteral("t1")).toDouble()));
            entry.text    = event.value(QStringLiteral("text")).toString().trimmed();
            if (entry.text.isEmpty()) return;
            if (event.contains(QStringLiteral("conf")))
                entry.confidence = float(event.value(QStringLiteral("conf")).toDouble());
            if (!m_glossary.isEmpty())
                entry.text = Glossary::applyToText(m_glossary, entry.text);
            emit segmentReady(entry);
        } else if (op == QLatin1String("progress")) {
            const int pct = qBound(0, event.value(QStringLiteral("pct")).toInt(), 99);
            const double eta = event.value(QStringLiteral("eta")).toDouble(-1.0);
            emit progressChanged(pct, eta >= 0.0
                ? tr("轉寫中… %1%（剩餘 %2）").arg(pct).arg(etaText(qint64(eta)))
                : tr("轉寫中… %1%").arg(pct));
        } else if (op == QLatin1String("warning")) {
            const QString msg = event.value(QStringLiteral("text")).toString().trimmed();
            if (!msg.isEmpty()) emit warning(msg.left(1000));
        } else if (op == QLatin1String("error")) {
            *error = event.value(QStringLiteral("text")).toString().left(2000);
            *done = true;
        } else if (op == QLatin1String("done")) {
            *done = true;
        }
    }

    void armIdle() {
        if (!m_serveReady) return;
        if (!m_idleTimer) {
            // Created here, not in the constructor: it must belong to this
            // worker's thread so its timeout runs on this event loop.
            m_idleTimer = new QTimer(this);
            m_idleTimer->setSingleShot(true);
            connect(m_idleTimer, &QTimer::timeout, this, &WhisperWorker::shutdownService);
        }
        m_idleTimer->start(10 * 60 * 1000);
    }

    void stopService() {
        if (m_runner && m_runner->state() != QProcess::NotRunning) {
            if (m_serveReady) {
                m_runner->write(QByteArrayLiteral("{\"op\":\"shutdown\"}\n"));
                m_runner->waitForBytesWritten(500);
            }
            if (!m_runner->waitForFinished(1500)) {
                m_runner->kill();
                m_runner->waitForFinished(2000);
            }
        }
        m_serveReady = false;
        m_rx.clear();
        if (childProcessId) childProcessId->store(0, std::memory_order_relaxed);
    }

    void parseSRT(const QString &text) {
        static QRegularExpression timeLine(
            R"((\d{2}:\d{2}:\d{2},\d{3})\s*-->\s*(\d{2}:\d{2}:\d{2},\d{3}))");
        SubtitleEntry cur; bool inBlock=false; int idx=0;
        auto emitEntry = [this](SubtitleEntry entry) {
            if (!m_glossary.isEmpty())
                entry.text = Glossary::applyToText(m_glossary, entry.text);
            emit segmentReady(entry);
        };
        for (const auto &raw : text.split('\n')) {
            QString line=raw.trimmed();
            if (line.isEmpty()) {
                if (inBlock && !cur.text.isEmpty()) { emitEntry(cur); cur={}; }
                inBlock=false; continue;
            }
            auto m=timeLine.match(line);
            if (m.hasMatch()) {
                cur.startMs=srtTimeToMs(m.captured(1));
                cur.endMs  =srtTimeToMs(m.captured(2));
                cur.index  =++idx; inBlock=true; continue;
            }
            bool ok; line.toInt(&ok);
            if (ok && !inBlock) continue;
            if (inBlock) { if (!cur.text.isEmpty()) cur.text+="\n"; cur.text+=line; }
        }
        if (inBlock && !cur.text.isEmpty()) emitEntry(cur);
    }

    QProcess *m_runner = nullptr;
    bool     m_serveReady = false;
    QByteArray m_rx;
    QTimer  *m_idleTimer = nullptr;
    QList<GlossaryEntry> m_glossary;
    int      m_sequence = 0;
};

#include "whisperengine.moc"

WhisperEngine::WhisperEngine(QObject *parent) : QObject(parent) {}

void WhisperEngine::killChildProcess() {
#ifdef Q_OS_WIN
    if (!m_childProcessId) return;
    if (m_childProcessId->load(std::memory_order_relaxed) <= 0) return;
    const qint64 pid = m_childProcessId->load(std::memory_order_relaxed);
    m_childProcessId->store(0, std::memory_order_relaxed);
    // Fire-and-forget teardown of the whole child tree. taskkill previously
    // blocked on waitForFinished(10000) on the UI thread, so pressing Stop
    // could freeze the interface for up to ten seconds; detaching removes
    // the wait entirely while producing the identical kill.
    QProcess::startDetached(QStringLiteral("taskkill"),
                            {QStringLiteral("/PID"), QString::number(pid),
                             QStringLiteral("/T"), QStringLiteral("/F")});
#endif
}

void WhisperEngine::stop() {
    m_stopRequested->store(true, std::memory_order_relaxed);
    killChildProcess();
}

WhisperEngine::~WhisperEngine() {
    // Both cancel paths have to be lit for the worker: the flag its polls read,
    // and the interruption request below. With only one of them set, teardown
    // would wait out the child's own timeout and always fall into the detach path.
    m_stopRequested->store(true, std::memory_order_relaxed);
    killChildProcess();
    if (m_thread) {
        m_thread->requestInterruption();
        m_thread->quit();
        // Bounded: the worker sits inside QProcess::waitForFinished() and now
        // observes the interruption request, so two seconds is normally plenty to
        // kill its child and unwind. If it is still running (an unresponsive
        // child), the thread is detached — destroying a live QThread aborts the
        // process, and blocking shutdown until the child's own timeout is exactly
        // the freeze this avoids. Its finished() connections then delete the
        // worker and the thread object.
        if (!m_thread->wait(2500)) {
            // The thread deletes itself through the finished() connection wired in
            // transcribe(); it only has to stop being this object's child.
            m_thread->setParent(nullptr);
        }
        m_thread = nullptr;
        m_worker = nullptr;
    }
}

void WhisperEngine::transcribe(const QString &videoPath, const WhisperParams &params) {
    if (m_busy) return;
    m_busy   = true;
    m_stopRequested->store(false, std::memory_order_relaxed);
    if (!m_thread) {
        // Created once: the thread (and the resident service child it owns) stays
        // alive between jobs. Jobs are serialised by m_busy.
        m_thread = new QThread(this);
        m_worker = new WhisperWorker();
        m_worker->childProcessId = m_childProcessId;
        m_worker->stopRequested  = m_stopRequested;
        m_worker->moveToThread(m_thread);
        connect(m_worker, &WhisperWorker::progressChanged, this, &WhisperEngine::progressChanged);
        connect(m_worker, &WhisperWorker::segmentReady,    this, &WhisperEngine::segmentReady);
        connect(m_worker, &WhisperWorker::warning,         this, &WhisperEngine::warning);
        connect(m_worker, &WhisperWorker::finished, this, [this](bool ok, const QString &err){
            m_busy = false;
            emit finished(ok,err);
        });
        connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
        connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
        m_thread->start();
    }
    WhisperParams job = params;
    const QString ffmpegPath = AppConfig::instance().paths.ffmpegPath;
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, videoPath, job, ffmpegPath] {
        worker->startJob(videoPath, job, ffmpegPath);
    }, Qt::QueuedConnection);
}
