#include "appupdatechecker.h"
#include "appconfig.h"
#include "securitypolicy.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QVersionNumber>

namespace {
bool isValidSha256Hex(const QString &hex) {
    if (hex.size() != 64) return false;
    for (QChar ch : hex) {
        const ushort u = ch.unicode();
        const bool isHex = (u >= '0' && u <= '9') || (u >= 'a' && u <= 'f') || (u >= 'A' && u <= 'F');
        if (!isHex) return false;
    }
    return true;
}

QString extractAssetDigestSha256(const QJsonObject &asset) {
    const QString digest = asset.value(QStringLiteral("digest")).toString().trimmed();
    if (!digest.startsWith(QStringLiteral("sha256:"), Qt::CaseInsensitive)) return {};
    const QString hex = digest.mid(7).trimmed().toLower();
    return isValidSha256Hex(hex) ? hex : QString();
}
} // namespace

AppUpdateChecker::AppUpdateChecker(QObject *parent) : QObject(parent) {
    m_network = new QNetworkAccessManager(this);
}

QString AppUpdateChecker::stripVersionPrefix(const QString &tag) {
    QString s = tag.trimmed();
    if (s.startsWith(QLatin1Char('v'), Qt::CaseInsensitive))
        s = s.mid(1);
    return s.trimmed();
}

bool AppUpdateChecker::isNewerVersion(const QString &currentVersion, const QString &candidateVersion) {
    const QString cur = stripVersionPrefix(currentVersion);
    const QString cand = stripVersionPrefix(candidateVersion);
    const QVersionNumber currentVer = QVersionNumber::fromString(cur);
    const QVersionNumber latestVer = QVersionNumber::fromString(cand);
    if (currentVer.isNull() || latestVer.isNull()) return false;
    return latestVer > currentVer;
}

QString AppUpdateChecker::parseSha256FromChecksums(const QByteArray &content, const QString &assetName) {
    const QString target = assetName.trimmed();
    if (target.isEmpty()) return {};
    const QString text = QString::fromUtf8(content);
    const QStringList rawLines = text.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);
    QStringList nonEmptyLines;
    nonEmptyLines.reserve(rawLines.size());
    for (const QString &raw : rawLines) {
        const QString trimmed = raw.trimmed();
        if (!trimmed.isEmpty() && !trimmed.startsWith(QLatin1Char('#')))
            nonEmptyLines.append(trimmed);
    }
    if (nonEmptyLines.isEmpty()) return {};

    static const QRegularExpression lineRe(QStringLiteral("^([0-9a-fA-F]{64})\\s+[*]?(.+)$"));
    for (const QString &line : nonEmptyLines) {
        const QRegularExpressionMatch m = lineRe.match(line);
        if (!m.hasMatch()) continue;
        QString name = m.captured(2).trimmed();
        if (name.startsWith(QStringLiteral("./")) || name.startsWith(QStringLiteral(".\\")))
            name = name.mid(2);
        const int slash = qMax(name.lastIndexOf(QLatin1Char('/')), name.lastIndexOf(QLatin1Char('\\')));
        if (slash >= 0) name = name.mid(slash + 1);
        if (name.compare(target, Qt::CaseInsensitive) == 0)
            return m.captured(1).toLower();
    }

    if (nonEmptyLines.size() == 1 && isValidSha256Hex(nonEmptyLines.first()))
        return nonEmptyLines.first().toLower();
    return {};
}

AppReleaseInfo AppUpdateChecker::parseReleaseJson(const QByteArray &jsonBytes,
                                                  bool portableMode,
                                                  const QString &fallbackReleaseUrl,
                                                  QString *errorOut) {
    AppReleaseInfo info;
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut) *errorOut = QObject::tr("Update service returned invalid JSON.");
        return info;
    }

    const QJsonObject obj = doc.object();
    const QString tag = obj.value(QStringLiteral("tag_name")).toString().trimmed();
    if (tag.isEmpty()) {
        if (errorOut) *errorOut = QObject::tr("Release version was not found.");
        return info;
    }

    info.tagName = tag;
    info.version = stripVersionPrefix(tag);
    const QString htmlUrl = obj.value(QStringLiteral("html_url")).toString().trimmed();
    info.releaseUrl = htmlUrl.isEmpty() ? fallbackReleaseUrl : htmlUrl;
    info.releaseNotes = obj.value(QStringLiteral("body")).toString().trimmed();
#ifdef Q_OS_MACOS
    Q_UNUSED(portableMode);
    info.isPortableAsset = false;
#else
    info.isPortableAsset = portableMode;
#endif

    const QJsonArray assets = obj.value(QStringLiteral("assets")).toArray();
    QJsonObject bestAsset;
    int bestScore = 0;
    QString exactShaUrl;
    QString sumsUrl;

    for (const QJsonValue &val : assets) {
        if (!val.isObject()) continue;
        const QJsonObject asset = val.toObject();
        const QString name = asset.value(QStringLiteral("name")).toString().trimmed();
        const QString dlUrl = asset.value(QStringLiteral("browser_download_url")).toString().trimmed();
        const QUrl parsedUrl(dlUrl);
        if (name.isEmpty() || !parsedUrl.isValid()
            || parsedUrl.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0
            || !SecurityPolicy::isAllowedDownloadUrl(parsedUrl)) {
            continue;
        }

        const QString lower = name.toLower();
        int score = 0;
#ifdef Q_OS_MACOS
        if (lower.contains(QStringLiteral("x86_64"))
            || lower.contains(QStringLiteral("x64"))
            || lower.contains(QStringLiteral("amd64"))
            || lower.contains(QStringLiteral("intel"))) {
            score = 0;
        } else if (lower.endsWith(QStringLiteral(".dmg"))) {
            if (lower.contains(QStringLiteral("arm64")) || lower.contains(QStringLiteral("aarch64")))
                score = 4;
            else if (lower.contains(QStringLiteral("universal")))
                score = 3;
            else if (lower.contains(QStringLiteral("macos")) || lower.contains(QStringLiteral("darwin")))
                score = 2;
            else
                score = 1;
        } else if (lower.endsWith(QStringLiteral(".zip"))
                   && (lower.contains(QStringLiteral("macos"))
                       || lower.contains(QStringLiteral("arm64"))
                       || lower.contains(QStringLiteral("aarch64"))
                       || lower.contains(QStringLiteral("universal")))) {
            score = (lower.contains(QStringLiteral("arm64")) || lower.contains(QStringLiteral("aarch64"))) ? 2 : 1;
        }
#else
        if (portableMode) {
            if (lower.endsWith(QStringLiteral(".zip"))) {
                score = lower.contains(QStringLiteral("portable")) ? 3 : 1;
            }
        } else {
            if (lower.endsWith(QStringLiteral(".exe"))) {
                score = lower.contains(QStringLiteral("setup")) ? 3 : 1;
            }
        }
#endif
        if (score > bestScore) {
            bestScore = score;
            bestAsset = asset;
        }

        if (lower == QStringLiteral("sha256sums.txt") || lower == QStringLiteral("checksums.txt"))
            sumsUrl = dlUrl;
    }

    if (bestScore > 0) {
        info.assetName = bestAsset.value(QStringLiteral("name")).toString().trimmed();
        info.assetUrl = bestAsset.value(QStringLiteral("browser_download_url")).toString().trimmed();
        info.assetSize = bestAsset.value(QStringLiteral("size")).toInteger();
        info.expectedSha256 = extractAssetDigestSha256(bestAsset);

        const QString expectedSidecar = info.assetName.toLower() + QStringLiteral(".sha256");
        for (const QJsonValue &val : assets) {
            if (!val.isObject()) continue;
            const QJsonObject asset = val.toObject();
            const QString name = asset.value(QStringLiteral("name")).toString().trimmed();
            const QString dlUrl = asset.value(QStringLiteral("browser_download_url")).toString().trimmed();
            const QUrl parsedUrl(dlUrl);
            if (name.toLower() == expectedSidecar
                && parsedUrl.isValid()
                && parsedUrl.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0
                && SecurityPolicy::isAllowedDownloadUrl(parsedUrl)) {
                exactShaUrl = dlUrl;
                break;
            }
        }
    }

    info.checksumsUrl = !exactShaUrl.isEmpty() ? exactShaUrl : sumsUrl;
    return info;
}

void AppUpdateChecker::check(const QString &owner, const QString &repo, bool manual) {
    if (m_checking) return;

    const QString ownerTrimmed = owner.trimmed();
    const QString repoTrimmed = repo.trimmed();
    if (ownerTrimmed.isEmpty() || repoTrimmed.isEmpty()) {
        emit checkFinished(false, false, manual, {},
                           QObject::tr("GitHub repository is not configured."));
        return;
    }

    m_checking = true;
    const QUrl url(QStringLiteral("https://api.github.com/repos/%1/%2/releases/latest")
                       .arg(ownerTrimmed, repoTrimmed));
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("YumuStudio/%1").arg(QStringLiteral(APP_VERSION)));
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::UserVerifiedRedirectPolicy);

    auto *reply = m_network->get(request);
    QTimer::singleShot(15000, reply, [reply] {
        if (reply && reply->isRunning()) reply->abort();
    });

    connect(reply, &QNetworkReply::redirected, reply, [reply](const QUrl &target) {
        if (!reply) return;
        const QUrl targetUrl = reply->url().resolved(target);
        if (SecurityPolicy::isAllowedMetadataRedirect(reply->url(), targetUrl))
            reply->redirectAllowed();
        else
            reply->abort();
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply, ownerTrimmed, repoTrimmed, manual] {
        m_checking = false;
        if (reply->error() != QNetworkReply::NoError) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QString message = (status == 403 || status == 429)
                ? QObject::tr("GitHub API rate limited. Please try again later.")
                : reply->errorString();
            emit checkFinished(false, false, manual, {}, message);
            reply->deleteLater();
            return;
        }

        const QString fallbackUrl =
            QStringLiteral("https://github.com/%1/%2/releases").arg(ownerTrimmed, repoTrimmed);
        QString parseErr;
        const AppReleaseInfo info = parseReleaseJson(
            reply->readAll(), AppConfig::isPortableMode(), fallbackUrl, &parseErr);
        reply->deleteLater();

        if (!parseErr.isEmpty()) {
            emit checkFinished(false, false, manual, {}, parseErr);
            return;
        }

        const bool updateAvailable = isNewerVersion(QStringLiteral(APP_VERSION), info.version);
        emit checkFinished(true, updateAvailable, manual, info, {});
    });
}
