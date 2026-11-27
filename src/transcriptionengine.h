#pragma once

#include "subtitlemodel.h"

#include <QObject>
#include <QPointer>
#include <QThread>
#include <atomic>
#include <memory>

struct TranscriptionJob {
    QString modelPath;
    QString cliPath;
    QString runtimeDir;
    QString language = QStringLiteral("auto");
    QString computeDevice = QStringLiteral("auto");
    int threads = 0;
    bool translate = false;
    bool useGlossary = true;
    QString customPrompt;
    bool nativeTimestamps = false;
    double maxAudioSeconds = -1.0;
};

class TranscriptionWorker;

// One façade for every ASR model. The only execution backend is the official
// transcribe.cpp library, called through yumu-transcribe.exe for crash and
// GPU-driver isolation.
class TranscriptionEngine : public QObject {
    Q_OBJECT
public:
    explicit TranscriptionEngine(QObject *parent = nullptr);
    ~TranscriptionEngine() override;

    void transcribe(const QString &mediaPath, const TranscriptionJob &job);
    void stop();
    bool isBusy() const { return m_busy; }
    bool stopRequested() const { return m_stopRequested->load(std::memory_order_relaxed); }

signals:
    // -1 means indeterminate progress.
    void progressChanged(int pct, const QString &message);
    void entriesReady(const QList<SubtitleEntry> &entries);
    void warning(const QString &message);
    void finished(bool ok, const QString &error);

private:
    bool m_busy = false;
    QPointer<QThread> m_thread;
    TranscriptionWorker *m_worker = nullptr;
    std::shared_ptr<std::atomic<qint64>> m_childProcessId =
        std::make_shared<std::atomic<qint64>>(0);
    std::shared_ptr<std::atomic<bool>> m_stopRequested =
        std::make_shared<std::atomic<bool>>(false);
    void killChildProcess();
};
