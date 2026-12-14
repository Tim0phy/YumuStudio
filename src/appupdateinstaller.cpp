#include "appupdateinstaller.h"
#include "appconfig.h"
#include "securitypolicy.h"
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUuid>

namespace {
QString formatMb(qint64 bytes) {
    return QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 1);
}
} // namespace

QString AppUpdateInstaller::findPortablePayloadDir(const QString &extractDir) {
    const QDir root(extractDir);
    if (QFileInfo::exists(root.filePath(QStringLiteral("YumuStudio.exe"))))
        return root.absolutePath();

    const QStringList subdirs = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    if (subdirs.size() == 1) {
        const QDir nested(root.filePath(subdirs.first()));
        if (QFileInfo::exists(nested.filePath(QStringLiteral("YumuStudio.exe"))))
            return nested.absolutePath();
    }
    return {};
}

bool AppUpdateInstaller::validateExtractedTree(const QString &extractDir) {
    const QString rootCanonical = QFileInfo(extractDir).canonicalFilePath();
    if (rootCanonical.isEmpty()) return false;
    const QString rootPrefix = rootCanonical.endsWith(QLatin1Char('/'))
        ? rootCanonical
        : (rootCanonical + QLatin1Char('/'));

    QDirIterator it(extractDir,
                    QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System | QDir::Hidden,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo fi = it.fileInfo();
        if (fi.isSymLink()) return false;
        const QString canonical = fi.canonicalFilePath();
        if (canonical.isEmpty()) return false;
        if (canonical != rootCanonical && !canonical.startsWith(rootPrefix))
            return false;
    }
    return true;
}

AppUpdateInstaller::AppUpdateInstaller(QObject *parent) : QObject(parent) {
    m_network = new QNetworkAccessManager(this);
}

AppUpdateInstaller::~AppUpdateInstaller() {
    cancelInternal(false);
}

void AppUpdateInstaller::startInstall(const AppReleaseInfo &release) {
    if (m_busy) return;

    m_cancelled = false;
    m_release = release;
    m_resolvedSha256 = release.expectedSha256.trimmed().toLower();
    m_downloadPath.clear();
    m_stagingDir.clear();

    const QUrl assetUrl(release.assetUrl);
    if (!release.hasDownloadableAsset() || !assetUrl.isValid()
        || assetUrl.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0
        || !SecurityPolicy::isAllowedDownloadUrl(assetUrl)) {
        emit finished(false, false, tr("No trusted download package is available for this release."));
        return;
    }

    if (!release.hasSha256Source()) {
        emit finished(false, false,
                      tr("This release does not include a SHA-256 checksum. Please download it manually from GitHub Releases."));
        return;
    }

    const QString cleanFileName = QFileInfo(release.assetName).fileName();
    if (cleanFileName.isEmpty() || cleanFileName == QStringLiteral(".")
        || cleanFileName == QStringLiteral("..") || cleanFileName != release.assetName) {
        emit finished(false, false, tr("Update package filename is invalid."));
        return;
    }

    const QString tempRoot = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    if (!tempRoot.isEmpty()) QDir().mkpath(tempRoot);
    if (!SecurityPolicy::isSafeTempRoot(tempRoot)) {
        emit finished(false, false, tr("Temporary directory is unsafe for downloading updates."));
        return;
    }

    m_stagingDir = QDir(tempRoot).filePath(
        QStringLiteral("yumu_update_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    if (!QDir().mkpath(m_stagingDir) || !SecurityPolicy::isSafeTempRoot(m_stagingDir)) {
        cleanupStaging();
        emit finished(false, false, tr("Failed to create update staging directory."));
        return;
    }

    m_downloadPath = QDir(m_stagingDir).filePath(cleanFileName);
    m_busy = true;

    if (m_resolvedSha256.isEmpty()) {
        fetchChecksumsAndDownload();
    } else {
        startAssetDownload();
    }
}

void AppUpdateInstaller::cancel() {
    cancelInternal(true);
}

void AppUpdateInstaller::cancelInternal(bool emitSignal) {
    if (!m_busy) return;
    m_cancelled = true;
    if (m_reply) {
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    if (m_outFile) {
        m_outFile->close();
        m_outFile->deleteLater();
        m_outFile = nullptr;
    }
    cleanupStaging();
    m_busy = false;
    if (emitSignal)
        emit finished(false, false, tr("Update cancelled."));
}

void AppUpdateInstaller::fetchChecksumsAndDownload() {
    const QUrl sumsUrl(m_release.checksumsUrl);
    if (!sumsUrl.isValid()
        || sumsUrl.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0
        || !SecurityPolicy::isAllowedDownloadUrl(sumsUrl)) {
        failAndCleanup(tr("Checksum URL is not from a trusted host."));
        return;
    }

    emit progressChanged(-1, tr("Fetching release checksums…"));

    QNetworkRequest req(sumsUrl);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("YumuStudio/%1").arg(QStringLiteral(APP_VERSION)));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::UserVerifiedRedirectPolicy);

    QNetworkReply *reply = m_network->get(req);
    m_reply = reply;

    QTimer::singleShot(20000, reply, [reply] {
        if (reply && reply->isRunning()) reply->abort();
    });

    connect(reply, &QNetworkReply::redirected, reply, [reply](const QUrl &target) {
        if (!reply) return;
        const QUrl resolved = reply->url().resolved(target);
        if (SecurityPolicy::isAllowedRedirect(reply->url(), resolved))
            reply->redirectAllowed();
        else
            reply->abort();
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_reply == reply) m_reply = nullptr;
        if (m_cancelled) {
            reply->deleteLater();
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            const QString err = reply->errorString();
            reply->deleteLater();
            failAndCleanup(tr("Failed to download release checksums: %1").arg(err));
            return;
        }

        const QByteArray payload = reply->readAll();
        reply->deleteLater();

        m_resolvedSha256 = AppUpdateChecker::parseSha256FromChecksums(payload, m_release.assetName);
        if (m_resolvedSha256.isEmpty()) {
            failAndCleanup(tr("Could not find SHA-256 checksum for %1.").arg(m_release.assetName));
            return;
        }
        startAssetDownload();
    });
}

void AppUpdateInstaller::startAssetDownload() {
    if (m_cancelled) return;

    m_outFile = new QFile(m_downloadPath, this);
    if (!m_outFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString err = m_outFile->errorString();
        m_outFile->deleteLater();
        m_outFile = nullptr;
        failAndCleanup(tr("Cannot write update file: %1").arg(err));
        return;
    }

    emit progressChanged(0, tr("Downloading %1…").arg(m_release.assetName));

    const QUrl assetUrl(m_release.assetUrl);
    QNetworkRequest req(assetUrl);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("YumuStudio/%1").arg(QStringLiteral(APP_VERSION)));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::UserVerifiedRedirectPolicy);

    QNetworkReply *reply = m_network->get(req);
    m_reply = reply;

    connect(reply, &QNetworkReply::redirected, reply, [reply](const QUrl &target) {
        if (!reply) return;
        const QUrl resolved = reply->url().resolved(target);
        if (SecurityPolicy::isAllowedRedirect(reply->url(), resolved))
            reply->redirectAllowed();
        else
            reply->abort();
    });

    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (!m_outFile || m_cancelled) return;
        const QByteArray chunk = reply->readAll();
        if (!chunk.isEmpty() && m_outFile->write(chunk) != chunk.size()) {
            reply->abort();
        }
    });

    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (m_cancelled) return;
        const qint64 effectiveTotal = total > 0 ? total : m_release.assetSize;
        if (effectiveTotal > 0) {
            const int pct = qBound(0, int((received * 100) / effectiveTotal), 100);
            emit progressChanged(pct, tr("Downloading update… %1 / %2 MB (%3%)")
                                          .arg(formatMb(received), formatMb(effectiveTotal))
                                          .arg(pct));
        } else {
            emit progressChanged(-1, tr("Downloading update… %1 MB").arg(formatMb(received)));
        }
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_reply == reply) m_reply = nullptr;
        if (m_cancelled) {
            reply->deleteLater();
            return;
        }

        bool writeOk = true;
        QString writeErr;
        if (m_outFile) {
            const QByteArray remaining = reply->readAll();
            if (!remaining.isEmpty() && m_outFile->write(remaining) != remaining.size()) {
                writeOk = false;
                writeErr = m_outFile->errorString();
            } else if (!m_outFile->flush()) {
                writeOk = false;
                writeErr = m_outFile->errorString();
            }
            m_outFile->close();
            m_outFile->deleteLater();
            m_outFile = nullptr;
        }

        if (reply->error() != QNetworkReply::NoError) {
            const QString err = reply->errorString();
            reply->deleteLater();
            failAndCleanup(tr("Download failed: %1").arg(err));
            return;
        }
        if (!writeOk) {
            reply->deleteLater();
            failAndCleanup(tr("Cannot write update file: %1").arg(writeErr));
            return;
        }
        reply->deleteLater();
        verifyAndLaunch(m_downloadPath);
    });
}

void AppUpdateInstaller::verifyAndLaunch(const QString &downloadedPath) {
    emit progressChanged(-1, tr("Verifying SHA-256 checksum…"));

    if (m_resolvedSha256.isEmpty() || !SecurityPolicy::verifyFileSha256(downloadedPath, m_resolvedSha256)) {
        failAndCleanup(tr("SHA-256 verification failed. The downloaded file was removed."));
        return;
    }

    QString err;
    const bool ok = m_release.isPortableAsset
        ? launchPortableUpdater(downloadedPath, &err)
        : launchInstaller(downloadedPath, &err);

    if (!ok) {
        failAndCleanup(err);
        return;
    }

    m_busy = false;
    emit finished(true, true, {});
}

bool AppUpdateInstaller::launchInstaller(const QString &installerPath, QString *errorOut) {
#ifdef Q_OS_MACOS
    emit progressChanged(-1, tr("Opening update package…"));
    const bool started = QProcess::startDetached(QStringLiteral("/usr/bin/open"), {installerPath});
    if (!started && errorOut)
        *errorOut = tr("Failed to open the update package.");
    return started;
#else
    emit progressChanged(-1, tr("Launching installer…"));
    const QStringList args = {
        QStringLiteral("/SILENT"),
        QStringLiteral("/CLOSEAPPLICATIONS"),
        QStringLiteral("/RESTARTAPPLICATIONS"),
    };
    const bool started = QProcess::startDetached(installerPath, args, QFileInfo(installerPath).absolutePath());
    if (!started && errorOut)
        *errorOut = tr("Failed to launch the installer.");
    return started;
#endif
}

bool AppUpdateInstaller::launchPortableUpdater(const QString &zipPath, QString *errorOut) {
#ifndef Q_OS_WIN
    Q_UNUSED(zipPath);
    if (errorOut) *errorOut = tr("Portable self-update is only supported on Windows.");
    return false;
#else
    emit progressChanged(-1, tr("Extracting portable update…"));
    const QString extractDir = QDir(m_stagingDir).filePath(QStringLiteral("extracted"));
    if (!QDir().mkpath(extractDir)) {
        if (errorOut) *errorOut = tr("Failed to create extraction folder.");
        return false;
    }

    QProcess tar;
    tar.setProcessChannelMode(QProcess::MergedChannels);
    tar.start(QStringLiteral("tar.exe"),
              { QStringLiteral("-xf"), zipPath, QStringLiteral("-C"), extractDir });
    if (!tar.waitForStarted(10000) || !tar.waitForFinished(120000)
        || tar.exitStatus() != QProcess::NormalExit || tar.exitCode() != 0) {
        if (errorOut) {
            const QString out = QString::fromLocal8Bit(tar.readAll()).trimmed();
            *errorOut = out.isEmpty()
                ? tr("Failed to extract the portable update archive.")
                : tr("Failed to extract the portable update archive: %1").arg(out.left(120));
        }
        return false;
    }

    if (!validateExtractedTree(extractDir)) {
        if (errorOut) *errorOut = tr("Update archive contains unsafe paths or symbolic links.");
        return false;
    }

    const QString payloadDir = findPortablePayloadDir(extractDir);
    if (payloadDir.isEmpty()) {
        if (errorOut) *errorOut = tr("Update archive does not contain YumuStudio.exe.");
        return false;
    }

    const QString appDir = QCoreApplication::applicationDirPath();
    const QString updaterSrc = QDir(appDir).filePath(QStringLiteral("yumu-updater.exe"));
    if (!QFileInfo::exists(updaterSrc)) {
        if (errorOut) *errorOut = tr("Portable updater helper (yumu-updater.exe) was not found.");
        return false;
    }

    const QString stagedUpdater = QDir(m_stagingDir).filePath(QStringLiteral("yumu-updater.exe"));
    QFile::remove(stagedUpdater);
    if (!QFile::copy(updaterSrc, stagedUpdater)) {
        if (errorOut) *errorOut = tr("Failed to stage portable updater helper.");
        return false;
    }

    const QString portableRoot = AppConfig::portableRoot();
    const QString relaunchExe = QDir(portableRoot).filePath(QStringLiteral("YumuStudio.exe"));
    const QStringList args = {
        QStringLiteral("--pid"), QString::number(QCoreApplication::applicationPid()),
        QStringLiteral("--source"), QDir::toNativeSeparators(payloadDir),
        QStringLiteral("--target"), QDir::toNativeSeparators(portableRoot),
        QStringLiteral("--relaunch"), QDir::toNativeSeparators(relaunchExe),
        QStringLiteral("--cleanup"), QDir::toNativeSeparators(m_stagingDir),
    };

    emit progressChanged(-1, tr("Applying portable update…"));
    const bool started = QProcess::startDetached(stagedUpdater, args, m_stagingDir);
    if (!started && errorOut)
        *errorOut = tr("Failed to launch the portable updater.");
    return started;
#endif
}

void AppUpdateInstaller::cleanupStaging() {
    if (!m_stagingDir.isEmpty()) {
        QDir(m_stagingDir).removeRecursively();
        m_stagingDir.clear();
    }
    m_downloadPath.clear();
}

void AppUpdateInstaller::failAndCleanup(const QString &error) {
    cleanupStaging();
    m_busy = false;
    emit finished(false, false, error);
}
