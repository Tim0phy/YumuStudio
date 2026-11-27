#pragma once
#include <QObject>
#include <QPointer>
#include <QThread>
#include <atomic>
#include <memory>
#include "subtitlemodel.h"

struct WhisperParams {
    QString engine = "transcribe.cpp";
    QString modelId;
    QString modelPath;
    // Kept in the persisted config for backward compatibility; the
    // transcribe.cpp runtime does not use a separate CLI or precision setting.
    QString cliPath;
    QString runnerPath;
    QString language  = "auto";
    QString computeDevice = "auto";
    QString precision = "auto";
    int     threads   = 4;
    bool    translate = false;
    bool    useGlossary = true;
    // Accurate mode: after transcription, send only the suspicious cues to the
    // configured correction service instead of the whole file.
    bool    autoRefine = false;
    // Free-text transcription prompt. Empty = no custom prompt.
    QString customPrompt;
};

class WhisperWorker;

class WhisperEngine : public QObject {
    Q_OBJECT
public:
    explicit WhisperEngine(QObject *parent = nullptr);
    ~WhisperEngine();

    void transcribe(const QString &videoPath, const WhisperParams &params);
    void stop();
    bool isBusy() const { return m_busy; }
    // True when the current job was cancelled by the user: the worker reports such a
    // job as finished(false, "stopped") and the UI must not call it a failure.
    bool stopRequested() const { return m_stopRequested->load(std::memory_order_relaxed); }

signals:
    void progressChanged(int pct, const QString &msg);
    void segmentReady(SubtitleEntry entry);
    void warning(const QString &msg);
    void finished(bool ok, const QString &error);

private:
    bool           m_busy   = false;
    QPointer<QThread> m_thread;
    WhisperWorker *m_worker = nullptr;
    // Shared with the worker instead of pointing at a member: a teardown that
    // detaches a still-running worker must not leave it writing into freed
    // memory (the atomic outlives this engine). Both flags the worker polls are
    // shared for that same reason.
    std::shared_ptr<std::atomic<qint64>> m_childProcessId =
        std::make_shared<std::atomic<qint64>>(0);
    std::shared_ptr<std::atomic<bool>> m_stopRequested =
        std::make_shared<std::atomic<bool>>(false);
    void killChildProcess();
};
