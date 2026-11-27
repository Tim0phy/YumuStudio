#pragma once
#include <QObject>
#include <QPointer>
#include <QThread>
#include <QUrl>
#include <QList>
#include <QStringList>
#include <QHash>

struct LocalModelFile {
    QString relativePath;
    QUrl url;
    QString sha256; // expected SHA-256 hex digest; empty = not verified
    QList<QUrl> mirrors;
    qint64 size = -1;
};

// Every supported model is one GGUF file executed by the single
// transcribe.cpp runtime. The language fields drive both Settings and the
// worker so a model never receives a language hint it does not accept.
struct LocalModelSpec {
    QString engine;
    QString id;
    QString name;
    QString description;
    LocalModelFile file;
    QString category;
    QString sizeLabel;
    int speedScore = 3;
    int accuracyScore = 3;
    QStringList tags;
    QStringList languages;
    bool acceptsLanguageHint = true;
    bool supportsLanguageDetection = false;
};

struct LocalEngineSpec {
    QString id;
    QString name;
    QString description;
    QString installedVersion;
    QUrl releaseApi;
    QUrl releaseUrl;
};

// Defined in the .cpp: runs the file-system halves of the model lifecycle
// (import copy and remove) off the UI thread.
class ModelFileWorker;

class LocalModelManager : public QObject {
    Q_OBJECT
public:
    explicit LocalModelManager(QObject *parent = nullptr);
    static QList<LocalModelSpec> catalog();
    static QList<LocalEngineSpec> engines();
    static LocalModelSpec find(const QString &modelId, bool *found = nullptr);
    static QStringList supportedLanguageCodes(const QString &engine, const QString &modelId);
    static QStringList allLanguageCodes();
    static bool supportsLanguage(const LocalModelSpec &spec, const QString &code);
    static QString defaultLanguage(const LocalModelSpec &spec);
    static QString resolveLanguage(const LocalModelSpec &spec, const QString &requested);
    static QString languageDisplayName(const QString &code);
    static QString defaultRoot();
    static QString modelDir(const QString &engine, const QString &id, const QString &root = {});
    static QString modelPath(const LocalModelSpec &spec, const QString &root = {});
    static bool isInstalled(const LocalModelSpec &spec, const QString &root = {});
    QStringList installed(const QString &engine, const QString &root = {});
    void download(const LocalModelSpec &spec, const QString &root = {});
    void cancel();
    // Blocking counterparts of the async calls below: they copy/delete GB-scale
    // payloads on the calling thread and must NOT be called from the UI thread.
    bool remove(const LocalModelSpec &spec, const QString &root = {});
    bool importFolder(const LocalModelSpec &spec, const QString &source, const QString &root, QString *error = nullptr);
    // UI-facing entry points: the file work runs on a worker thread and settles
    // through importFinished() / removeFinished(). One file job at a time.
    void importFolderAsync(const LocalModelSpec &spec, const QString &source, const QString &root);
    void removeAsync(const LocalModelSpec &spec, const QString &root);
    bool isFileJobBusy() const { return m_fileThread != nullptr; }
    void checkEngineUpdates();
signals:
    void progress(const QString &engine, const QString &id, qint64 received, qint64 total);
    void finished(const QString &engine, const QString &id, bool ok, const QString &message);
    void importFinished(const QString &engine, const QString &id, bool ok, const QString &message);
    void removeFinished(const QString &engine, const QString &id, bool ok, const QString &message);
    void engineUpdateFinished(const QString &engine, bool ok, const QString &installedVersion,
                              const QString &latestVersion, bool updateAvailable, const QString &message);
private:
    void downloadNext();
    void startFileJob(ModelFileWorker *worker);
    void finish(bool ok, const QString &message);
    QString installedCacheKey(const QString &engine, const QString &root) const;
    class QNetworkAccessManager *m_network = nullptr;
    class DownloadJob *m_downloadJob = nullptr;
    LocalModelSpec m_current;
    QString m_root;
    QHash<QString, class QNetworkReply *> m_updateReplies;
    // Install cache: key = engine+sep+root, val = list of installed model ids.
    QHash<QString, QStringList> m_installedCache;
    // Worker thread of the current import/remove job; null when idle.
    QPointer<QThread> m_fileThread;
    bool m_userCancelled = false;
};
