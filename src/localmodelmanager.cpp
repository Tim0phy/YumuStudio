#include "localmodelmanager.h"

#include "appconfig.h"
#include "downloadjob.h"
#include "releaseresolver.h"
#include "securitypolicy.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

namespace {
QString cleanSha(const QString &value)
{
    const QString sha = value.trimmed().toLower();
    return QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(sha).hasMatch() ? sha : QString();
}
} // namespace

LocalModelManager::LocalModelManager(QObject *parent) : QObject(parent)
{
    m_network = new QNetworkAccessManager(this);
    m_network->setProxy(QNetworkProxy::applicationProxy());
    m_catalogResolver = new ReleaseResolver(this);
    connect(m_catalogResolver, &ReleaseResolver::finished, this,
            [this](bool ok, const QString &, const ReleaseResolver::Asset &asset, const QString &message) {
        if (!ok) {
            emit catalogUpdateFinished(false, message);
            return;
        }
        QString sha = cleanSha(asset.sha256);
        if (sha.isEmpty() && asset.name == QLatin1String("catalog.db")) {
            // The v0.5.1 catalog is the bundled fallback. A newer database without
            // a digest is refused rather than installed unverified.
            sha.clear();
        }
        if (sha.isEmpty()) {
            emit catalogUpdateFinished(false, tr("The catalog update has no trusted SHA-256 digest."));
            return;
        }
        m_catalogTempPath = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
            .filePath(QStringLiteral("yumu-catalog-%1.db").arg(QCoreApplication::applicationPid()));
        QFile::remove(m_catalogTempPath);
        m_catalogDownload = new DownloadJob(this);
        connect(m_catalogDownload, &DownloadJob::finished, this,
                [this](bool downloadOk, const QString &downloadMessage) {
            if (m_catalogDownload) { m_catalogDownload->deleteLater(); m_catalogDownload = nullptr; }
            if (!downloadOk) {
                emit catalogUpdateFinished(false, downloadMessage);
                return;
            }
            QString error;
            const bool replaced = ModelCatalog::replaceCacheFromFile(m_catalogTempPath, &error);
            QFile::remove(m_catalogTempPath);
            emit catalogUpdateFinished(replaced, replaced
                ? tr("Model catalog updated.") : error);
        });
        DownloadJob::Request request;
        request.destinationPath = m_catalogTempPath;
        request.sources = {DownloadJob::Source{asset.url.toString(), sha, asset.size}};
        m_catalogDownload->start(request);
    });
}

LocalModelManager::~LocalModelManager()
{
    cancel();
    if (m_fileThread) {
        m_fileThread->wait(3000);
    }
}

bool LocalModelManager::isDownloading() const
{
    return m_download != nullptr || m_reply != nullptr;
}

bool LocalModelManager::isFileJobBusy() const
{
    return m_fileThread != nullptr;
}

QString LocalModelManager::defaultRoot()
{
    if (AppConfig::isPortableMode())
        return QDir(AppConfig::portableRoot()).filePath(QStringLiteral("models"));
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("models"));
}

QString LocalModelManager::modelDir(const QString &variant, const QString &root)
{
    const QString base = root.trimmed().isEmpty() ? defaultRoot() : root.trimmed();
    return QDir(base).filePath(QStringLiteral("transcribe.cpp/") + variant);
}

QString LocalModelManager::modelPath(const CatalogModel &model, const QString &quant,
                                     const QString &root)
{
    const CatalogQuant q = model.quant(quant);
    if (q.filename.isEmpty()) return {};
    return QDir(modelDir(model.variant, root)).filePath(q.filename);
}

bool LocalModelManager::isInstalled(const CatalogModel &model, const QString &quant,
                                    const QString &root, QString *path)
{
    const QString file = modelPath(model, quant, root);
    const bool valid = !file.isEmpty() && QFileInfo(file).isFile() && QFileInfo(file).size() > 1024;
    if (valid && path) *path = file;
    return valid;
}

void LocalModelManager::download(const CatalogModel &model, const QString &quant,
                                 const QString &root)
{
    if (isDownloading() || m_fileThread) {
        emit finished(model.variant, quant, false, tr("Another model operation is already running."));
        return;
    }
    if (model.publishedRepo.isEmpty()) {
        emit finished(model.variant, quant, false, tr("This model has no published GGUF repository."));
        return;
    }
    const CatalogQuant q = model.quant(quant);
    if (q.filename.isEmpty()) {
        emit finished(model.variant, quant, false, tr("Invalid model quantization."));
        return;
    }
    m_model = model;
    m_quant = quant;
    m_root = root.trimmed().isEmpty() ? defaultRoot() : root.trimmed();
    m_destination = modelPath(model, quant, m_root);
    m_expectedSha.clear();
    m_expectedSize = q.size;

    const QUrl url(QStringLiteral("https://huggingface.co/api/models/%1/tree/main?recursive=true")
                       .arg(model.publishedRepo));
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("YumuStudio/3.0"));
    request.setRawHeader("Accept", "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::UserVerifiedRedirectPolicy);
    m_reply = m_network->get(request);
    connect(m_reply, &QNetworkReply::redirected, this, [this](const QUrl &target) {
        if (m_reply && SecurityPolicy::isAllowedDownloadUrl(m_reply->url().resolved(target)))
            m_reply->redirectAllowed();
        else if (m_reply)
            m_reply->abort();
    });
    connect(m_reply, &QNetworkReply::finished, this, [this] {
        if (!m_reply) return;
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        const QByteArray payload = reply->readAll();
        const bool ok = reply->error() == QNetworkReply::NoError;
        const QString error = reply->errorString();
        reply->deleteLater();
        if (!ok) { fail(tr("Cannot read Hugging Face metadata: %1").arg(error)); return; }

        const QJsonArray entries = QJsonDocument::fromJson(payload).array();
        const CatalogQuant quant = m_model.quant(m_quant);
        QString sha;
        qint64 size = -1;
        for (const QJsonValue &value : entries) {
            const QJsonObject item = value.toObject();
            if (item.value(QStringLiteral("path")).toString() != quant.filename) continue;
            const QJsonObject lfs = item.value(QStringLiteral("lfs")).toObject();
            sha = cleanSha(lfs.value(QStringLiteral("oid")).toString());
            size = item.value(QStringLiteral("size")).toVariant().toLongLong();
            break;
        }
        if (sha.isEmpty()) {
            fail(tr("Hugging Face did not provide a trusted SHA-256 digest for %1.")
                     .arg(quant.filename));
            return;
        }
        startDownload(m_model, m_quant, m_destination, sha, size);
    });
}

void LocalModelManager::startDownload(const CatalogModel &model, const QString &quant,
                                      const QString &destination, const QString &sha256, qint64 size)
{
    QDir().mkpath(QFileInfo(destination).absolutePath());
    m_expectedSha = sha256;
    m_expectedSize = size;
    m_download = new DownloadJob(this);
    connect(m_download, &DownloadJob::progress, this,
            [this, model, quant](qint64 received, qint64 total) {
        emit progress(model.variant, quant, received, total);
    });
    connect(m_download, &DownloadJob::finished, this,
            [this, model, quant](bool ok, const QString &message) {
        if (m_download) { m_download->deleteLater(); m_download = nullptr; }
        if (!ok) { emit finished(model.variant, quant, false, message); return; }
        QJsonObject manifest;
        manifest.insert(QStringLiteral("complete"), true);
        manifest.insert(QStringLiteral("variant"), model.variant);
        manifest.insert(QStringLiteral("quant"), quant);
        manifest.insert(QStringLiteral("file"), QFileInfo(m_destination).fileName());
        manifest.insert(QStringLiteral("sha256"), m_expectedSha);
        manifest.insert(QStringLiteral("size"), double(m_expectedSize));
        QFile file(QDir(QFileInfo(m_destination).absolutePath())
                       .filePath(quant + QStringLiteral(".json")));
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            file.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
        emit finished(model.variant, quant, true, tr("Model installed."));
    });
    DownloadJob::Request request;
    request.destinationPath = destination;
    request.sources = {DownloadJob::Source{
        model.downloadUrl(quant), sha256, size}};
    m_download->start(request);
}

void LocalModelManager::fail(const QString &message)
{
    emit finished(m_model.variant, m_quant, false, message);
}

void LocalModelManager::cancel()
{
    if (m_reply && m_reply->isRunning()) m_reply->abort();
    if (m_download) m_download->cancel();
    if (m_catalogDownload) m_catalogDownload->cancel();
    if (m_catalogResolver) m_catalogResolver->cancel();
}

void LocalModelManager::startFileJob(QThread *thread)
{
    if (!thread) return;
    m_fileThread = thread;
    connect(thread, &QThread::finished, this, [this, thread] {
        if (m_fileThread == thread) m_fileThread = nullptr;
        thread->deleteLater();
    });
    thread->start();
}

void LocalModelManager::removeAsync(const QString &path)
{
    if (m_fileThread || isDownloading()) {
        emit removeFinished(path, false, tr("Another model operation is already running."));
        return;
    }
    const QString target = QFileInfo(path).absoluteFilePath();
    const QString defaultPrefix = QDir(defaultRoot()).absolutePath().toLower();
    const QString configuredRoot = AppConfig::instance().paths.modelRoot.trimmed();
    const QString configuredPrefix = QDir(configuredRoot).absolutePath().toLower();
    const QString normalizedTarget = QDir::cleanPath(target).toLower();
    const bool insideDefault = normalizedTarget.startsWith(defaultPrefix + QLatin1Char('/'));
    const bool insideConfigured = !configuredRoot.isEmpty()
        && normalizedTarget.startsWith(configuredPrefix + QLatin1Char('/'));
    if (!insideDefault && !insideConfigured) {
        emit removeFinished(path, false, tr("Refusing to remove a file outside the model folder."));
        return;
    }
    QThread *thread = QThread::create([this, path, target] {
        const bool ok = QFileInfo(target).isDir() ? QDir(target).removeRecursively() : QFile::remove(target);
        QString error;
        if (!ok) error = tr("Cannot remove %1.").arg(target);
        QMetaObject::invokeMethod(this, [this, path, ok, error] {
            emit removeFinished(path, ok, ok ? tr("Model removed.") : error);
        }, Qt::QueuedConnection);
    });
    startFileJob(thread);
}

void LocalModelManager::importGgufAsync(const QString &source, const QString &root)
{
    if (m_fileThread || isDownloading()) {
        emit importFinished(source, false, tr("Another model operation is already running."));
        return;
    }
    const QString base = root.trimmed().isEmpty() ? defaultRoot() : root.trimmed();
    QThread *thread = QThread::create([this, source, base] {
        QFile input(source);
        if (!input.open(QIODevice::ReadOnly) || input.read(4) != "GGUF") {
            QMetaObject::invokeMethod(this, [this, source] {
                emit importFinished(source, false, tr("The selected file is not a GGUF model."));
            }, Qt::QueuedConnection);
            return;
        }
        input.close();
        const QString dir = QDir(base).filePath(QStringLiteral("custom"));
        QDir().mkpath(dir);
        QFileInfo info(source);
        QString destination = QDir(dir).filePath(info.fileName());
        for (int suffix = 1; QFileInfo::exists(destination); ++suffix)
            destination = QDir(dir).filePath(info.completeBaseName()
                + QStringLiteral("-%1.gguf").arg(suffix));
        const bool ok = QFile::copy(source, destination);
        QMetaObject::invokeMethod(this, [this, source, destination, ok] {
            emit importFinished(source, ok, ok ? destination
                : tr("Cannot copy the GGUF model into the model folder."));
        }, Qt::QueuedConnection);
    });
    startFileJob(thread);
}

void LocalModelManager::checkCatalogUpdate()
{
    if (isDownloading() || m_catalogDownload || m_catalogResolver->isRunning()) {
        emit catalogUpdateFinished(false, tr("Another model operation is already running."));
        return;
    }
    m_catalogResolver->resolve(QStringLiteral("handy-computer/transcribe.cpp"),
                               {QStringLiteral("^catalog\\.db$")});
}
