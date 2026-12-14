#include "releaseresolver.h"

#include "securitypolicy.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <QXmlStreamReader>

#include <algorithm>

namespace {

QString releaseTagFromUrl(const QString &href)
{
    const QUrl url(href);
    static const QString marker = QStringLiteral("/releases/tag/");
    const int index = url.path().indexOf(marker);
    if (index < 0) return {};
    return QUrl::fromPercentEncoding(url.path().mid(index + marker.size()).toUtf8());
}

QList<int> versionParts(const QString &name)
{
    QList<int> parts;
    const QRegularExpression re(QStringLiteral(R"((\d+)\.(\d+))"));
    auto matches = re.globalMatch(name);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        parts << match.captured(1).toInt() << match.captured(2).toInt();
    }
    return parts;
}

bool versionDescending(const QString &left, const QString &right)
{
    const QList<int> a = versionParts(left);
    const QList<int> b = versionParts(right);
    return std::lexicographical_compare(b.cbegin(), b.cend(), a.cbegin(), a.cend());
}

} // namespace

ReleaseResolver::ReleaseResolver(QObject *parent)
    : QObject(parent), m_network(new QNetworkAccessManager(this))
{
}

void ReleaseResolver::resolve(const QString &repository, const QStringList &assetPatterns)
{
    if (m_running) return;

    m_repository = repository.trimmed();
    m_patterns = assetPatterns;
    m_tags.clear();
    m_previousError.clear();
    m_tagIndex = 0;
    m_running = true;
    m_cancelled = false;

    if (m_repository.isEmpty() || m_patterns.isEmpty()) {
        settle(false, tr("發佈來源設定不完整。"));
        return;
    }

    const QUrl apiUrl(QStringLiteral("https://api.github.com/repos/%1/releases?per_page=30")
                          .arg(m_repository));
    request(apiUrl, Phase::ReleasesApi);
}

void ReleaseResolver::request(const QUrl &url, Phase phase)
{
    if (!m_running || m_cancelled) return;
    if (!SecurityPolicy::isAllowedMetadataUrl(url)) {
        settle(false, tr("發佈中繼資料來源不在允許清單中：%1").arg(url.host()));
        return;
    }

    emit logLine(tr("→ %1").arg(url.toString()));

    QNetworkRequest networkRequest(url);
    networkRequest.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("YumuStudio/2.0"));
    networkRequest.setRawHeader("Accept", "application/vnd.github+json, application/atom+xml, text/html");
    networkRequest.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    networkRequest.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferNetwork);
    networkRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                            QNetworkRequest::UserVerifiedRedirectPolicy);

    m_reply = m_network->get(networkRequest);
    if (!m_reply) {
        settle(false, tr("無法啟動發佈來源查詢。"));
        return;
    }

    connect(m_reply, &QNetworkReply::redirected, this, [this](const QUrl &target) {
        if (!m_reply) return;
        const QUrl targetUrl = m_reply->url().resolved(target);
        if (SecurityPolicy::isAllowedMetadataRedirect(m_reply->url(), targetUrl)) {
            m_reply->redirectAllowed();
        } else {
            m_reply->abort();
        }
    });

    const QPointer<QNetworkReply> guardedReply(m_reply);
    QTimer::singleShot(30 * 1000, this, [guardedReply] {
        if (guardedReply && guardedReply->isRunning()) guardedReply->abort();
    });

    connect(m_reply, &QNetworkReply::finished, this, [this, phase] {
        if (!m_running || !m_reply) return;

        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        const QByteArray payload = reply->readAll();
        const bool ok = reply->error() == QNetworkReply::NoError;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString error = reply->errorString();
        reply->deleteLater();

        if (m_cancelled) {
            settle(false, tr("已取消發佈來源查詢。"));
            return;
        }

        if (!ok) {
            const QString message = status > 0
                ? tr("發佈來源回應 HTTP %1：%2").arg(status).arg(error)
                : tr("查詢發佈來源失敗：%1").arg(error);
            if (phase == Phase::ReleasesApi) {
                m_previousError = message;
                emit logLine(tr("GitHub API 無法使用，改讀官方 releases feed。"));
                request(QUrl(QStringLiteral("https://github.com/%1/releases.atom").arg(m_repository)),
                        Phase::AtomFeed);
                return;
            }
            if (phase == Phase::ExpandedAssets) {
                fetchNextTag();
                return;
            }
            settle(false, message);
            return;
        }

        switch (phase) {
        case Phase::ReleasesApi:
            parseReleasesApi(payload);
            break;
        case Phase::AtomFeed:
            parseAtomFeed(payload);
            break;
        case Phase::ExpandedAssets:
            parseExpandedAssets(payload);
            break;
        }
    });
}

void ReleaseResolver::parseReleasesApi(const QByteArray &payload)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
    const QJsonArray releases = document.isArray()
        ? document.array()
        : (document.isObject() ? QJsonArray{document.object()} : QJsonArray());

    if (parseError.error != QJsonParseError::NoError || releases.isEmpty()) {
        m_previousError = tr("GitHub API 回應不是有效的發佈清單。");
        emit logLine(tr("GitHub API 回應格式無法使用，改讀官方 releases feed。"));
        request(QUrl(QStringLiteral("https://github.com/%1/releases.atom").arg(m_repository)),
                Phase::AtomFeed);
        return;
    }

    for (const QJsonValue &value : releases) {
        const QJsonObject release = value.toObject();
        if (release.value("draft").toBool()) continue;

        QList<Asset> assets;
        for (const QJsonValue &assetValue : release.value("assets").toArray()) {
            const QJsonObject item = assetValue.toObject();
            Asset asset;
            asset.name = item.value("name").toString();
            asset.url = QUrl(item.value("browser_download_url").toString());
            asset.sha256 = item.value("digest").toString();
            asset.size = item.value("size").toVariant().toLongLong();
            if (!asset.name.isEmpty() && asset.url.isValid()) assets << asset;
        }

        Asset selected;
        if (chooseBestAsset(assets, m_patterns, &selected)) {
            settle(true, tr("已從 GitHub API 選用 %1。").arg(selected.name),
                   release.value("tag_name").toString(), selected);
            return;
        }
    }

    m_previousError = tr("GitHub API 的最近發佈沒有符合條件的資產。");
    emit logLine(tr("GitHub API 找不到可用資產，改讀官方 releases feed。"));
    request(QUrl(QStringLiteral("https://github.com/%1/releases.atom").arg(m_repository)),
            Phase::AtomFeed);
}

void ReleaseResolver::parseAtomFeed(const QByteArray &payload)
{
    QXmlStreamReader xml(payload);
    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement() || xml.name() != QLatin1String("link")) continue;

        const QString href = xml.attributes().value(QStringLiteral("href")).toString();
        const QString tag = releaseTagFromUrl(href);
        if (!tag.isEmpty() && !m_tags.contains(tag)) m_tags << tag;
        if (m_tags.size() >= 12) break;
    }

    if (xml.hasError() || m_tags.isEmpty()) {
        const QString message = m_previousError.isEmpty()
            ? tr("官方 releases feed 沒有可用的版本標籤。")
            : m_previousError + QStringLiteral(" ") + tr("官方 releases feed 也沒有可用的版本標籤。");
        settle(false, message);
        return;
    }

    m_tagIndex = 0;
    fetchNextTag();
}

void ReleaseResolver::fetchNextTag()
{
    if (!m_running || m_cancelled) return;
    if (m_tagIndex >= m_tags.size()) {
        const QString message = m_previousError.isEmpty()
            ? tr("最近發佈頁面均沒有符合條件的資產。")
            : m_previousError + QStringLiteral(" ") + tr("最近發佈頁面均沒有符合條件的資產。");
        settle(false, message);
        return;
    }

    const QString tag = m_tags.at(m_tagIndex++);
    const QString encodedTag = QString::fromLatin1(QUrl::toPercentEncoding(tag));
    const QUrl pageUrl(QStringLiteral("https://github.com/%1/releases/expanded_assets/%2")
                           .arg(m_repository, encodedTag));
    request(pageUrl, Phase::ExpandedAssets);
}

void ReleaseResolver::parseExpandedAssets(const QByteArray &payload)
{
    const QString html = QString::fromUtf8(payload);
    QList<Asset> assets;
    const QRegularExpression linkRe(QStringLiteral(R"re(href\s*=\s*"([^"]+)")re"),
                                    QRegularExpression::CaseInsensitiveOption);
    auto matches = linkRe.globalMatch(html);
    while (matches.hasNext()) {
        QString href = matches.next().captured(1);
        href.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
        const QUrl url = QUrl(QStringLiteral("https://github.com/")).resolved(QUrl(href));
        if (!url.path().contains(QStringLiteral("/releases/download/"))) continue;

        Asset asset;
        asset.name = QUrl::fromPercentEncoding(QFileInfo(url.path()).fileName().toUtf8());
        asset.url = url;
        if (!asset.name.isEmpty() && !asset.name.endsWith(QLatin1String(".sig"), Qt::CaseInsensitive))
            assets << asset;
    }

    Asset selected;
    if (chooseBestAsset(assets, m_patterns, &selected)) {
        const QString tag = m_tagIndex > 0 && m_tagIndex <= m_tags.size()
            ? m_tags.at(m_tagIndex - 1) : QString();
        settle(true, tr("已從官方發佈頁面選用 %1。").arg(selected.name), tag, selected);
        return;
    }

    fetchNextTag();
}

bool ReleaseResolver::chooseBestAsset(const QList<Asset> &assets, const QStringList &patterns,
                                      Asset *selected)
{
    struct Match {
        int patternIndex = 0;
        Asset asset;
    };

    QList<Match> matches;
    for (const Asset &asset : assets) {
        for (int patternIndex = 0; patternIndex < patterns.size(); ++patternIndex) {
            const QRegularExpression expression(patterns.at(patternIndex),
                                                QRegularExpression::CaseInsensitiveOption);
            if (expression.match(asset.name).hasMatch()) {
                matches << Match{patternIndex, asset};
                break;
            }
        }
    }

    if (matches.isEmpty()) return false;

    std::stable_sort(matches.begin(), matches.end(), [](const Match &a, const Match &b) {
        if (a.patternIndex != b.patternIndex) return a.patternIndex < b.patternIndex;
        if (versionDescending(a.asset.name, b.asset.name)) return true;
        if (versionDescending(b.asset.name, a.asset.name)) return false;
        return a.asset.name.size() < b.asset.name.size();
    });

    if (selected) *selected = matches.first().asset;
    return true;
}

void ReleaseResolver::settle(bool ok, const QString &message)
{
    settle(ok, message, {}, {});
}

void ReleaseResolver::settle(bool ok, const QString &message, const QString &tag,
                             const Asset &asset)
{
    if (!m_running) return;
    m_running = false;
    clearReply();
    emit finished(ok, tag, asset, message);
}

void ReleaseResolver::clearReply()
{
    if (!m_reply) return;
    m_reply->disconnect(this);
    if (m_reply->isRunning()) m_reply->abort();
    m_reply->deleteLater();
    m_reply = nullptr;
}

void ReleaseResolver::cancel()
{
    if (!m_running) return;
    m_cancelled = true;
    if (m_reply && m_reply->isRunning()) {
        m_reply->abort();
        return;
    }
    settle(false, tr("已取消發佈來源查詢。"));
}
