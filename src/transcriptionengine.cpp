#include "transcriptionengine.h"

#include "appconfig.h"
#include "audiosegmenter.h"
#include "backendcatalog.h"
#include "glossary.h"
#include "securitypolicy.h"
#include "subtitlerefiner.h"
#include "transcribeprotocol.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

#include <memory>

#ifdef Q_OS_UNIX
#include <signal.h>
#endif

namespace {

class ChildProcessIdGuard {
public:
    explicit ChildProcessIdGuard(std::shared_ptr<std::atomic<qint64>> slot) : m_slot(std::move(slot)) {}
    ~ChildProcessIdGuard() { clear(); }
    void publish(qint64 pid) const
    {
        if (m_slot) m_slot->store(pid, std::memory_order_relaxed);
    }
    void clear() const
    {
        if (m_slot) m_slot->store(0, std::memory_order_relaxed);
    }

private:
    std::shared_ptr<std::atomic<qint64>> m_slot;
};

bool extractWav(const QString &mediaPath, const QString &wavPath, const QString &ffmpeg,
                QString *error, const std::shared_ptr<std::atomic<qint64>> &pidSlot)
{
    if (!SecurityPolicy::isSafeMediaInputPath(mediaPath)) {
        if (error) *error = QObject::tr("Invalid or unsafe media input path: %1").arg(mediaPath);
        return false;
    }
    ChildProcessIdGuard guard(pidSlot);
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(ffmpeg, {QStringLiteral("-y"), QStringLiteral("-i"), mediaPath,
                           QStringLiteral("-ar"), QStringLiteral("16000"),
                           QStringLiteral("-ac"), QStringLiteral("1"),
                           QStringLiteral("-sample_fmt"), QStringLiteral("s16"),
                           QStringLiteral("-f"), QStringLiteral("wav"), wavPath});
    if (!process.waitForStarted(10000)) {
        if (error) *error = QObject::tr("Could not start FFmpeg: %1").arg(process.errorString());
        return false;
    }
    guard.publish(process.processId());
    if (!process.waitForFinished(300000)) {
        process.kill();
        process.waitForFinished(5000);
        if (error) *error = QObject::tr("FFmpeg timed out while extracting audio.");
        return false;
    }
    const QString output = QString::fromUtf8(process.readAll());
    if (process.exitCode() != 0) {
        if (error) *error = output.isEmpty()
            ? QObject::tr("FFmpeg exited with code %1.").arg(process.exitCode())
            : output.left(2000);
        return false;
    }
    if (!QFileInfo::exists(wavPath) || QFileInfo(wavPath).size() <= 44) {
        if (error) *error = QObject::tr("FFmpeg did not create a valid WAV file.");
        return false;
    }
    return true;
}

QString combinedPrompt(const TranscriptionJob &job)
{
    QStringList parts;
    const QString custom = job.customPrompt.trimmed();
    if (!custom.isEmpty()) parts << custom;
    if (job.useGlossary) {
        const QList<GlossaryEntry> glossary = Glossary::load();
        if (!glossary.isEmpty()) {
            const QString prompt = Glossary::hotwordPromptNatural(glossary, 30);
            if (!prompt.isEmpty()) parts << prompt;
        }
    }
    return parts.join(QLatin1Char(' '));
}

QString normalisedKey(const QString &path)
{
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? QFileInfo(path).absoluteFilePath() : canonical);
}

} // namespace

class TranscriptionWorker : public QObject {
    Q_OBJECT
public:
    QString mediaPath;
    TranscriptionJob job;
    QString ffmpegPath;
    std::shared_ptr<std::atomic<qint64>> childProcessId;
    std::shared_ptr<std::atomic<bool>> stopRequested;

    bool cancelRequested() const
    {
        return (stopRequested && stopRequested->load(std::memory_order_relaxed))
            || QThread::currentThread()->isInterruptionRequested();
    }

signals:
    void progressChanged(int pct, const QString &message);
    void entriesReady(const QList<SubtitleEntry> &entries);
    void warning(const QString &message);
    void finished(bool ok, const QString &error);

public slots:
    void run()
    {
        ChildProcessIdGuard childGuard(childProcessId);
        job.customPrompt = SecurityPolicy::sanitizePrompt(job.customPrompt);
        QFileInfo modelInfo(job.modelPath);
        if (!modelInfo.isFile() || modelInfo.size() < 1024) {
            emit finished(false, tr("Model file is missing or invalid: %1").arg(job.modelPath));
            return;
        }
        if (job.cliPath.isEmpty() || !QFileInfo::exists(job.cliPath)
            || job.runtimeDir.isEmpty() || !QFileInfo::exists(
                QDir(job.runtimeDir).filePath(BackendCatalog::runtimeLibraryName()))) {
            emit finished(false, tr("The transcribe.cpp runtime is not installed."));
            return;
        }

        auto &config = AppConfig::instance();
        QString tempRoot = config.system.useCustomTemp && !config.system.tempPath.trimmed().isEmpty()
            ? config.system.tempPath.trimmed()
            : QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                  .filePath(QStringLiteral("yumu_studio"));
        if (config.system.useCustomTemp && !SecurityPolicy::isSafeTempRoot(tempRoot)) {
            emit warning(tr("Custom temp path is not in a safe location; using system temp instead."));
            tempRoot = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                           .filePath(QStringLiteral("yumu_studio"));
        }
        if (!QDir().mkpath(tempRoot)) {
            emit finished(false, tr("Cannot create temporary directory: %1").arg(tempRoot));
            return;
        }
        QTemporaryDir jobDir(QDir(tempRoot).filePath(QStringLiteral("job-XXXXXX")));
        if (!jobDir.isValid()) {
            emit finished(false, tr("Cannot create a private temporary job directory."));
            return;
        }

        emit progressChanged(5, tr("Extracting audio..."));
        const QString wavPath = QDir(jobDir.path()).filePath(QStringLiteral("audio.wav"));
        QString error;
        if (!extractWav(mediaPath, wavPath,
                        ffmpegPath.isEmpty() ? QStringLiteral("ffmpeg") : ffmpegPath,
                        &error, childProcessId)) {
            if (cancelRequested()) emit finished(false, tr("已由使用者停止轉寫。"));
            else emit finished(false, tr("FFmpeg failed to extract audio.\n\n%1").arg(error.left(2000)));
            return;
        }

        emit progressChanged(12, tr("Preparing speech regions..."));
        QVector<float> samples;
        int sampleRate = 0;
        if (!AudioSegmenter::readWav16Mono(wavPath, &samples, &sampleRate, &error)) {
            emit finished(false, error);
            return;
        }
        const qint64 durationMs = sampleRate > 0
            ? qint64(samples.size()) * 1000 / sampleRate : 0;

        const bool nativeWholeFile = job.nativeTimestamps
            && (job.maxAudioSeconds <= 0.0 || durationMs <= job.maxAudioSeconds * 1000.0);
        QVector<SpeechRegion> regions;
        if (nativeWholeFile) {
            regions << SpeechRegion{0, durationMs};
        } else {
            const double maxRegion = job.maxAudioSeconds > 0.0
                ? qBound(10.0, job.maxAudioSeconds - 1.0, 30.0) : 30.0;
            regions = AudioSegmenter::detect(samples, sampleRate, maxRegion);
        }
        if (regions.isEmpty()) {
            emit finished(false, tr("No speech was detected in this media."));
            return;
        }

        struct RegionInput {
            SpeechRegion region;
            QString path;
        };
        QList<RegionInput> inputs;
        for (int i = 0; i < regions.size(); ++i) {
            RegionInput input;
            input.region = regions.at(i);
            if (nativeWholeFile) {
                input.path = wavPath;
            } else {
                input.path = QDir(jobDir.path()).filePath(QStringLiteral("chunk-%1.wav").arg(i, 4, 10, QLatin1Char('0')));
                if (!AudioSegmenter::writeWavRegion(input.path, samples, sampleRate,
                                                    input.region.startMs, input.region.endMs, &error)) {
                    emit finished(false, error);
                    return;
                }
            }
            inputs << input;
        }

        const QString batchPath = QDir(jobDir.path()).filePath(QStringLiteral("batch.txt"));
        QFile batch(batchPath);
        if (!batch.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            emit finished(false, tr("Cannot write the transcription batch file."));
            return;
        }
        QHash<QString, RegionInput> regionByFile;
        for (const RegionInput &input : inputs) {
            batch.write(input.path.toUtf8());
            batch.write("\n");
            regionByFile.insert(normalisedKey(input.path), input);
        }
        batch.close();

        QStringList args;
        args << QStringLiteral("--runtime-dir") << job.runtimeDir
             << QStringLiteral("-m") << QFileInfo(job.modelPath).absoluteFilePath()
             << QStringLiteral("--batch") << batchPath
             << QStringLiteral("--batch-jsonl")
             << QStringLiteral("--timestamps") << QStringLiteral("auto")
             << QStringLiteral("--backend")
             << (job.computeDevice.isEmpty() ? QStringLiteral("auto") : job.computeDevice);
        if (job.language != QLatin1String("auto") && !job.language.isEmpty())
            args << QStringLiteral("--language") << job.language;
        if (job.threads > 0)
            args << QStringLiteral("--threads") << QString::number(job.threads);
        if (job.translate)
            args << QStringLiteral("--translate");
        if (job.useGlossary && QFileInfo::exists(Glossary::filePath()))
            args << QStringLiteral("--vocabulary-file") << Glossary::filePath();
        const QString prompt = combinedPrompt(job);
        if (!prompt.isEmpty())
            args << QStringLiteral("--prompt") << prompt;

        emit progressChanged(nativeWholeFile ? -1 : 15,
                             nativeWholeFile ? tr("Transcribing with %1...").arg(modelInfo.completeBaseName())
                                             : tr("Transcribing %1 speech regions...").arg(inputs.size()));
        QProcess process;
        process.setProcessChannelMode(QProcess::SeparateChannels);
        BackendCatalog::applyProcessEnvironment(process);
        process.start(job.cliPath, args);
        if (!process.waitForStarted(15000)) {
            emit finished(false, tr("Could not start the transcription bridge.\n%1").arg(process.errorString()));
            return;
        }
        childGuard.publish(process.processId());

        QByteArray pending;
        QByteArray diagnostics;
        int completed = 0;
        int failures = 0;
        int emitted = 0;
        QElapsedTimer timer;
        timer.start();

        auto consumeLines = [&](bool flush) {
            const QList<QByteArray> lines = pending.split('\n');
            pending = flush ? QByteArray() : lines.last();
            const int count = flush ? lines.size() : lines.size() - 1;
            for (int i = 0; i < count; ++i) {
                const QByteArray line = lines.at(i).trimmed();
                if (line.isEmpty()) continue;
                TranscribeProtocol::Result result;
                bool ignored = false;
                QString parseError;
                if (!TranscribeProtocol::parseResultLine(line, &result, &ignored, &parseError)) {
                    if (!line.startsWith('{')) diagnostics.append(line + '\n');
                    continue;
                }
                if (ignored) continue;

                const RegionInput input = regionByFile.value(normalisedKey(result.file),
                                                              RegionInput{SpeechRegion{0, durationMs}, wavPath});
                QString conversionError;
                const bool native = job.nativeTimestamps || !result.segments.isEmpty();
                QList<SubtitleEntry> entries = TranscribeProtocol::toEntries(
                    result, 0, input.region.startMs, input.region.endMs, native, &conversionError);
                if (!conversionError.isEmpty() && !result.resultPresent) {
                    ++failures;
                    emit warning(tr("One speech region failed: %1").arg(conversionError));
                } else if (!conversionError.isEmpty()) {
                    emit warning(tr("Partial transcript kept: %1").arg(conversionError));
                }

                if (!native && !entries.isEmpty()) {
                    RefineParams params;
                    params.maxCharsPerLine = 16;
                    params.maxLines = 2;
                    params.maxCueMs = 6000;
                    entries = SubtitleRefiner::refine(entries, params);
                }
                if (!entries.isEmpty()) {
                    emitted += entries.size();
                    emit entriesReady(entries);
                }
                ++completed;
                if (!nativeWholeFile) {
                    const int pct = 15 + (75 * completed) / qMax(1, inputs.size());
                    emit progressChanged(pct, tr("Transcribed %1 of %2 regions...")
                                                 .arg(completed).arg(inputs.size()));
                }
            }
        };

        while (!process.waitForFinished(150)) {
            if (cancelRequested()) {
                process.kill();
                process.waitForFinished(5000);
                emit finished(false, tr("已由使用者停止轉寫。"));
                return;
            }
            if (timer.elapsed() > 120LL * 60LL * 1000LL) {
                process.kill();
                process.waitForFinished(5000);
                emit finished(false, tr("The transcription bridge timed out after 120 minutes."));
                return;
            }
            pending += process.readAllStandardOutput();
            diagnostics += process.readAllStandardError();
            consumeLines(false);
        }
        pending += process.readAllStandardOutput();
        diagnostics += process.readAllStandardError();
        consumeLines(true);
        childGuard.clear();

        if (cancelRequested()) {
            emit finished(false, tr("已由使用者停止轉寫。"));
            return;
        }
        if (process.exitCode() != 0 && emitted == 0) {
            const QString detail = QString::fromUtf8(diagnostics).trimmed();
            emit finished(false, tr("The transcription bridge failed (exit code %1).\n\n%2")
                                     .arg(process.exitCode())
                                     .arg(detail.isEmpty() ? process.errorString() : detail.left(4000)));
            return;
        }
        if (emitted == 0) {
            emit finished(false, tr("No speech was recognized in this media."));
            return;
        }
        if (failures > 0) {
            emit warning(tr("%1 speech region(s) failed; the remaining subtitles were kept.")
                             .arg(failures));
        }
        emit progressChanged(100, tr("Recognition complete"));
        emit finished(true, {});
    }
};

#include "transcriptionengine.moc"

TranscriptionEngine::TranscriptionEngine(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<QList<SubtitleEntry>>("QList<SubtitleEntry>");
}

void TranscriptionEngine::killChildProcess()
{
    if (!m_childProcessId) return;
    const qint64 pid = m_childProcessId->exchange(0, std::memory_order_relaxed);
    if (pid <= 0) return;
#ifdef Q_OS_WIN
    QProcess::startDetached(QStringLiteral("taskkill"),
                            {QStringLiteral("/PID"), QString::number(pid),
                             QStringLiteral("/T"), QStringLiteral("/F")});
#elif defined(Q_OS_UNIX)
    ::kill(static_cast<pid_t>(pid), SIGKILL);
#endif
}

void TranscriptionEngine::transcribe(const QString &mediaPath, const TranscriptionJob &job)
{
    if (m_busy) return;
    m_busy = true;
    m_stopRequested->store(false, std::memory_order_relaxed);
    m_thread = new QThread(this);
    m_worker = new TranscriptionWorker();
    m_worker->mediaPath = mediaPath;
    m_worker->job = job;
    m_worker->ffmpegPath = AppConfig::instance().paths.ffmpegPath;
    m_worker->childProcessId = m_childProcessId;
    m_worker->stopRequested = m_stopRequested;
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::started, m_worker, &TranscriptionWorker::run);
    connect(m_worker, &TranscriptionWorker::progressChanged, this, &TranscriptionEngine::progressChanged);
    connect(m_worker, &TranscriptionWorker::entriesReady, this, &TranscriptionEngine::entriesReady);
    connect(m_worker, &TranscriptionWorker::warning, this, &TranscriptionEngine::warning);
    connect(m_worker, &TranscriptionWorker::finished, this, [this](bool ok, const QString &error) {
        m_busy = false;
        if (m_thread) m_thread->quit();
        emit finished(ok, error);
    });
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);
    m_thread->start();
}

void TranscriptionEngine::stop()
{
    m_stopRequested->store(true, std::memory_order_relaxed);
    killChildProcess();
}

TranscriptionEngine::~TranscriptionEngine()
{
    m_stopRequested->store(true, std::memory_order_relaxed);
    killChildProcess();
    if (m_thread) {
        m_thread->requestInterruption();
        m_thread->quit();
        if (!m_thread->wait(2000)) m_thread->setParent(nullptr);
        m_thread = nullptr;
        m_worker = nullptr;
    }
}
