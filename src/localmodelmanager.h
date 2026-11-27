#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

#include "modelcatalog.h"

class DownloadJob;
class QNetworkAccessManager;
class QThread;
class ReleaseResolver;

class LocalModelManager : public QObject {
    Q_OBJECT
public:
    explicit LocalModelManager(QObject *parent = nullptr);
    ~LocalModelManager() override;

    static QString defaultRoot();
    static QString modelDir(const QString &variant, const QString &root = {});
    static QString modelPath(const CatalogModel &model, const QString &quant,
                             const QString &root = {});
    static bool isInstalled(const CatalogModel &model, const QString &quant,
                            const QString &root = {}, QString *path = nullptr);

    void download(const CatalogModel &model, const QString &quant, const QString &root = {});
    void cancel();
    bool isDownloading() const { return m_download != nullptr || m_reply != nullptr; }

    void removeAsync(const QString &path);
    void importGgufAsync(const QString &source, const QString &root = {});
    bool isFileJobBusy() const { return m_fileThread != nullptr; }

    void checkCatalogUpdate();

signals:
    void progress(const QString &variant, const QString &quant, qint64 received, qint64 total);
    void finished(const QString &variant, const QString &quant, bool ok, const QString &message);
    void importFinished(const QString &path, bool ok, const QString &message);
    void removeFinished(const QString &path, bool ok, const QString &message);
    void catalogUpdateFinished(bool ok, const QString &message);

private:
    void startDownload(const CatalogModel &model, const QString &quant,
                       const QString &destination, const QString &sha256, qint64 size);
    void fail(const QString &message);
    void startFileJob(QThread *thread);

    QNetworkAccessManager *m_network = nullptr;
    DownloadJob *m_download = nullptr;
    QPointer<class QNetworkReply> m_reply;
    QPointer<QThread> m_fileThread;
    CatalogModel m_model;
    QString m_quant;
    QString m_root;
    QString m_destination;
    QString m_expectedSha;
    qint64 m_expectedSize = -1;

    ReleaseResolver *m_catalogResolver = nullptr;
    DownloadJob *m_catalogDownload = nullptr;
    QString m_catalogTempPath;
};
