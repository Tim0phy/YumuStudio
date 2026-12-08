#pragma once
#include "appupdatechecker.h"
#include <QObject>
#include <QPointer>
#include <QString>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

class AppUpdateInstaller : public QObject {
    Q_OBJECT
public:
    explicit AppUpdateInstaller(QObject *parent = nullptr);
    ~AppUpdateInstaller() override;

    bool isBusy() const { return m_busy; }
    void startInstall(const AppReleaseInfo &release);
    void cancel();

    static bool validateExtractedTree(const QString &extractDir);
    static QString findPortablePayloadDir(const QString &extractDir);

signals:
    // percent is 0..100 during download, or -1 for indeterminate stages.
    void progressChanged(int percent, const QString &status);
    void finished(bool ok, bool readyToRestart, const QString &error);

private:
    void cancelInternal(bool emitSignal);
    void fetchChecksumsAndDownload();
    void startAssetDownload();
    void verifyAndLaunch(const QString &downloadedPath);
    bool launchInstaller(const QString &installerPath, QString *errorOut);
    bool launchPortableUpdater(const QString &zipPath, QString *errorOut);
    void cleanupStaging();
    void failAndCleanup(const QString &error);

    QNetworkAccessManager *m_network = nullptr;
    QPointer<QNetworkReply> m_reply;
    QFile *m_outFile = nullptr;
    AppReleaseInfo m_release;
    QString m_resolvedSha256;
    QString m_stagingDir;
    QString m_downloadPath;
    bool m_busy = false;
    bool m_cancelled = false;
};
