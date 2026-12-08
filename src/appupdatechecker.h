#pragma once
#include <QObject>
#include <QString>

class QNetworkAccessManager;

struct AppReleaseInfo {
    QString tagName;
    QString version;
    QString releaseUrl;
    QString releaseNotes;
    QString assetName;
    QString assetUrl;
    qint64  assetSize = 0;
    QString expectedSha256;
    QString checksumsUrl;
    bool    isPortableAsset = false;

    bool hasDownloadableAsset() const { return !assetUrl.isEmpty() && !assetName.isEmpty(); }
    bool hasSha256Source() const { return !expectedSha256.isEmpty() || !checksumsUrl.isEmpty(); }
};

class AppUpdateChecker : public QObject {
    Q_OBJECT
public:
    explicit AppUpdateChecker(QObject *parent = nullptr);

    // Query GitHub Releases for the latest version.
    void check(const QString &owner, const QString &repo, bool manual = false);
    bool isChecking() const { return m_checking; }

    static QString stripVersionPrefix(const QString &tag);
    static bool isNewerVersion(const QString &currentVersion, const QString &candidateVersion);
    static AppReleaseInfo parseReleaseJson(const QByteArray &jsonBytes,
                                           bool portableMode,
                                           const QString &fallbackReleaseUrl = {},
                                           QString *errorOut = nullptr);
    static QString parseSha256FromChecksums(const QByteArray &content, const QString &assetName);

signals:
    void checkFinished(bool ok, bool updateAvailable, bool manual,
                       const AppReleaseInfo &release,
                       const QString &error);

private:
    QNetworkAccessManager *m_network = nullptr;
    bool m_checking = false;
};
