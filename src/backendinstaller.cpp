#include "backendinstaller.h"

#include "archiveutil.h"
#include "downloadjob.h"
#include "releaseresolver.h"
#include "securitypolicy.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QUuid>

namespace {
enum class TarPhase { None, List, Extract };

QString versionFromAsset(const QString &name)
{
    const QRegularExpression re(QStringLiteral("-(\\d+\\.\\d+\\.\\d+)-"));
    const auto match = re.match(name);
    return match.hasMatch() ? match.captured(1) : QString();
}
} // namespace

BackendInstaller::BackendInstaller(QObject *parent) : QObject(parent)
{
    m_resolver = new ReleaseResolver(this);
    connect(m_resolver, &ReleaseResolver::logLine, this, &BackendInstaller::logLine);
    connect(m_resolver, &ReleaseResolver::finished, this,
            [this](bool ok, const QString &, const ReleaseResolver::Asset &asset, const QString &message) {
        if (!m_busy || m_cancelled) return;
        if (!ok) {
            finish(false, message);
            return;
        }
        BackendAsset resolved{asset.name, asset.url.toString(), asset.sha256, asset.size};
        if (resolved.sha256.trimmed().isEmpty()) {
            const BackendAsset fallback = BackendCatalog::fallbackAssetNamed(resolved.name);
            if (!fallback.sha256.isEmpty() && fallback.url == resolved.url)
                resolved.sha256 = fallback.sha256;
            if (resolved.size < 0) resolved.size = fallback.size;
        }
        if (resolved.sha256.isEmpty()) {
            finish(false, tr("The release asset has no trusted SHA-256 digest."));
            return;
        }
        m_asset = resolved;
        download(resolved);
    });

    m_tar = new QProcess(this);
    m_tar->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_tar, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (!m_busy || error != QProcess::FailedToStart) return;
        finish(false, tr("Could not start tar: %1").arg(m_tar->errorString()));
    });
    connect(m_tar, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus status) {
        if (!m_busy) return;
        const TarPhase phase = m_tar->property("phase").toInt() == int(TarPhase::List)
            ? TarPhase::List : TarPhase::Extract;
        m_tar->setProperty("phase", int(TarPhase::None));
        if (m_cancelled) {
            finish(false, tr("已取消安裝。"));
            return;
        }
        if (status != QProcess::NormalExit || exitCode != 0) {
            finish(false, tr("Archive extraction failed: %1")
                              .arg(QString::fromUtf8(m_tar->readAllStandardError()).left(2000)));
            return;
        }

        if (phase == TarPhase::List) {
            const QStringList members = QString::fromUtf8(m_tar->readAllStandardOutput())
                .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            if (members.isEmpty()) {
                finish(false, tr("The downloaded archive is empty."));
                return;
            }
            for (const QString &member : members) {
                if (!ArchiveUtil::isSafeMemberName(member)) {
                    finish(false, tr("The archive contains an unsafe path: %1").arg(member));
                    return;
                }
            }
            emit progressDetailed(m_variantId, 92, tr("Extracting runtime..."));
            m_tar->setProperty("phase", int(TarPhase::Extract));
            m_tar->start(QStringLiteral("tar"),
                         {QStringLiteral("-xf"), m_archivePath,
                          QStringLiteral("-C"), m_stagingDir});
            return;
        }
        finalize();
    });
}

BackendInstaller::~BackendInstaller()
{
    cancel();
}

bool BackendInstaller::isBusy(const QString &variantId) const
{
    return m_busy && m_variantId == variantId;
}

QString BackendInstaller::installLabel(const QString &variantId)
{
    return BackendCatalog::variantLabel(variantId);
}

void BackendInstaller::install(const QString &variantId)
{
    if (m_busy) return;
    bool found = false;
    m_spec = BackendCatalog::find(variantId, &found);
    if (!found) {
        emit finished(variantId, false, tr("Unknown runtime variant."));
        return;
    }
    m_busy = true;
    m_cancelled = false;
    m_variantId = variantId;
    m_asset = {};
    // The bridge executable is compiled against the v0.5.1 C ABI. Pin the
    // matching native package instead of silently accepting a newer 0.x ABI.
    if (!m_spec.fallbackAssets.isEmpty()) {
        m_asset = m_spec.fallbackAssets.first();
        emit progressDetailed(variantId, 2, tr("Preparing the official runtime..."));
        download(m_asset);
        return;
    }
    emit progressDetailed(variantId, 2, tr("Finding the runtime..."));
    resolveAsset();
}

void BackendInstaller::resolveAsset()
{
    m_resolver->resolve(m_spec.releaseRepo, m_spec.assetPatterns);
}

void BackendInstaller::download(const BackendAsset &asset)
{
    const QString parent = QFileInfo(BackendCatalog::variantDir(m_variantId)).absolutePath();
    QDir().mkpath(parent);
    m_archivePath = QDir(parent).filePath(QStringLiteral(".download-%1-%2")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces), asset.name));
    m_download = new DownloadJob(this);
    connect(m_download, &DownloadJob::logLine, this, &BackendInstaller::logLine);
    connect(m_download, &DownloadJob::progress, this, [this](qint64 received, qint64 total) {
        if (total > 0) emit progressDetailed(m_variantId, 5 + int((received * 70) / total),
                                             tr("Downloading runtime..."));
    });
    connect(m_download, &DownloadJob::finished, this, [this](bool ok, const QString &message) {
        if (m_download) { m_download->deleteLater(); m_download = nullptr; }
        if (!m_busy) return;
        if (m_cancelled) { finish(false, tr("已取消安裝。")); return; }
        if (!ok) { finish(false, message); return; }
        extract();
    });
    DownloadJob::Request request;
    request.destinationPath = m_archivePath;
    request.sources = {DownloadJob::Source{asset.url, asset.sha256, asset.size}};
    m_download->start(request);
}

void BackendInstaller::extract()
{
    m_stagingDir = BackendCatalog::variantDir(m_variantId)
        + QStringLiteral(".staging-")
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!QDir().mkpath(m_stagingDir)) {
        finish(false, tr("Cannot create a staging directory."));
        return;
    }
    emit progressDetailed(m_variantId, 80, tr("Checking archive..."));
    m_tar->setProperty("phase", int(TarPhase::List));
    m_tar->start(QStringLiteral("tar"), {QStringLiteral("-tf"), m_archivePath});
}

void BackendInstaller::finalize()
{
    emit progressDetailed(m_variantId, 96, tr("Activating runtime..."));
    // Verify no symlink inside the extracted staging tree uses an absolute target
    // or points outside the staging directory.
    if (SecurityPolicy::hasUnsafeSymlinks(m_stagingDir)) {
        finish(false, tr("The runtime archive contains an unsafe symbolic link."));
        return;
    }

    const QString libName = BackendCatalog::runtimeLibraryName();
    QString runtimeLib;
    QDirIterator it(m_stagingDir, {libName}, QDir::Files,
                    QDirIterator::Subdirectories);
    if (it.hasNext()) runtimeLib = QDir::cleanPath(it.next());
    if (runtimeLib.isEmpty()) {
        finish(false, tr("The runtime archive does not contain %1.").arg(libName));
        return;
    }

    const QString relative = QDir(m_stagingDir).relativeFilePath(runtimeLib);
    const QString target = BackendCatalog::variantDir(m_variantId);
    if (QFileInfo::exists(target) && !QDir(target).removeRecursively()) {
        finish(false, tr("Cannot replace the existing runtime."));
        return;
    }
    if (!QDir().rename(m_stagingDir, target)) {
        finish(false, tr("Cannot move the runtime into place."));
        return;
    }
    m_stagingDir.clear();
    runtimeLib = QDir(target).filePath(relative);

    QJsonObject manifest;
    manifest.insert(QStringLiteral("complete"), true);
    manifest.insert(QStringLiteral("engine"), QStringLiteral("transcribe.cpp"));
    manifest.insert(QStringLiteral("variant"), m_variantId);
    manifest.insert(QStringLiteral("version"), versionFromAsset(m_asset.name));
    manifest.insert(QStringLiteral("asset"), m_asset.name);
    manifest.insert(QStringLiteral("sha256"), m_asset.sha256);
    manifest.insert(QStringLiteral("runtimeDir"), QFileInfo(relative).path());
    manifest.insert(QStringLiteral("library"), relative);
    if (!BackendCatalog::writeManifest(m_variantId, manifest)) {
        finish(false, tr("Cannot write the runtime manifest."));
        return;
    }
    BackendCatalog::activateVariant(m_variantId);
    finish(true, tr("%1 installed.").arg(m_spec.name));
}

void BackendInstaller::finish(bool ok, const QString &message)
{
    if (!m_busy) return;
    m_busy = false;
    cleanupFiles();
    emit progressDetailed(m_variantId, ok ? 100 : 0, message);
    emit finished(m_variantId, ok, message);
    m_cancelled = false;
}

void BackendInstaller::cleanupFiles()
{
    if (m_tar && m_tar->state() != QProcess::NotRunning) {
        m_tar->kill();
        m_tar->waitForFinished(2000);
    }
    if (m_download) {
        m_download->cancel();
        m_download->deleteLater();
        m_download = nullptr;
    }
    if (!m_archivePath.isEmpty()) QFile::remove(m_archivePath);
    if (!m_stagingDir.isEmpty()) QDir(m_stagingDir).removeRecursively();
    m_archivePath.clear();
    m_stagingDir.clear();
}

void BackendInstaller::cancel()
{
    if (!m_busy) return;
    m_cancelled = true;
    if (m_resolver) m_resolver->cancel();
    if (m_download) m_download->cancel();
    if (m_tar && m_tar->state() != QProcess::NotRunning) m_tar->kill();
    finish(false, tr("已取消安裝。"));
}
