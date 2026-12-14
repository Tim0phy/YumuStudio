#pragma once

#include <QList>
#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

// Resolves the newest usable release asset for a GitHub repository. It uses
// the REST API first, then the public Atom feed plus GitHub's expanded-asset
// HTML so a rate limit, API change or renamed nightly tag does not make the
// installer blind.
class ReleaseResolver : public QObject {
    Q_OBJECT
public:
    struct Asset {
        QString name;
        QUrl url;
        QString sha256;
        qint64 size = -1;
    };

    explicit ReleaseResolver(QObject *parent = nullptr);

    void resolve(const QString &repository, const QStringList &assetPatterns);
    void cancel();
    bool isRunning() const { return m_running; }

    static bool chooseBestAsset(const QList<Asset> &assets, const QStringList &patterns,
                                Asset *selected = nullptr);

signals:
    void logLine(const QString &line);
    void finished(bool ok, const QString &tag, const Asset &asset, const QString &message);

private:
    enum class Phase { ReleasesApi, AtomFeed, ExpandedAssets };

    void request(const QUrl &url, Phase phase);
    void parseReleasesApi(const QByteArray &payload);
    void parseAtomFeed(const QByteArray &payload);
    void fetchNextTag();
    void parseExpandedAssets(const QByteArray &payload);
    void settle(bool ok, const QString &message);
    void settle(bool ok, const QString &message, const QString &tag,
                const Asset &asset);
    void clearReply();

    QNetworkAccessManager *m_network = nullptr;
    QPointer<QNetworkReply> m_reply;
    QString m_repository;
    QStringList m_patterns;
    QStringList m_tags;
    QString m_previousError;
    int m_tagIndex = 0;
    bool m_running = false;
    bool m_cancelled = false;
};
