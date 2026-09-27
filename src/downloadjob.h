#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

// One resumable HTTP download with ordered source fallbacks. The job owns all
// partial-file and retry state so callers only have to describe the artifact.
class DownloadJob : public QObject {
    Q_OBJECT
public:
    struct Source {
        QUrl url;
        QString sha256;
        qint64 expectedSize = -1;
    };

    struct Request {
        QString destinationPath;
        QList<Source> sources;
        int maxRetriesPerSource = 3;
    };

    explicit DownloadJob(QObject *parent = nullptr);

    void start(const Request &request);
    void cancel();
    bool isRunning() const { return m_running; }

signals:
    void progress(qint64 received, qint64 total);
    void logLine(const QString &line);
    void finished(bool ok, const QString &message);

private:
    void beginSource();
    void prepareWritePosition(QNetworkReply *reply, QFile *file);
    void retryOrAdvance(const QString &message, bool retryable, int retryAfterSeconds = -1);
    bool verifyCompletedFile(QString *error);
    void settle(bool ok, const QString &message, bool removePartial = false);
    void cleanupReplyAndFile();

    static bool sourceMatches(const Source &a, const Source &b);
    static QString normalizedSha256(const QString &digest);
    static int retryDelayMs(int attempt, int retryAfterSeconds);

    QNetworkAccessManager *m_network = nullptr;
    QTimer *m_stallTimer = nullptr;
    QPointer<QNetworkReply> m_reply;
    QFile *m_file = nullptr;

    Request m_request;
    int m_sourceIndex = 0;
    int m_retryCount = 0;
    bool m_running = false;
    bool m_cancelled = false;
    bool m_stallAbort = false;
    bool m_writePrepared = false;
    qint64 m_resumeOffset = 0;
    qint64 m_received = 0;
    qint64 m_total = 0;
    QString m_partPath;
    QString m_lastError;

    QElapsedTimer m_activityTimer;
};
