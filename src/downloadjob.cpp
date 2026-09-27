#include "downloadjob.h"
#include "securitypolicy.h"

#include <QCoreApplication>
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>

namespace {

bool isRetryableHttpStatus(int status)
{
    if (status == 403 || status == 408 || status == 425 || status == 429) return true;
    return status >= 500 && status <= 599;
}

bool isRetryableReplyError(QNetworkReply *reply)
{
    if (!reply) return false;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (isRetryableHttpStatus(status)) return true;

    switch (reply->error()) {
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::RemoteHostClosedError:
    case QNetworkReply::HostNotFoundError:
    case QNetworkReply::TimeoutError:
    case QNetworkReply::TemporaryNetworkFailureError:
    case QNetworkReply::NetworkSessionFailedError:
    case QNetworkReply::ProxyConnectionRefusedError:
    case QNetworkReply::ProxyConnectionClosedError:
    case QNetworkReply::ProxyNotFoundError:
    case QNetworkReply::ProxyTimeoutError:
    case QNetworkReply::UnknownNetworkError:
        return true;
    default:
        return false;
    }
}

int retryAfterSeconds(QNetworkReply *reply)
{
    if (!reply) return -1;
    bool ok = false;
    const int seconds = reply->rawHeader("Retry-After").trimmed().toInt(&ok);
    if (ok && seconds >= 0) return seconds;

    const QByteArray header = reply->rawHeader("Retry-After").trimmed();
    if (header.isEmpty()) return -1;
    const QDateTime retryAt = QDateTime::fromString(QString::fromLatin1(header), Qt::RFC2822Date);
    if (!retryAt.isValid()) return -1;
    const qint64 secondsUntil = QDateTime::currentDateTimeUtc().secsTo(retryAt.toUTC());
    return secondsUntil > 0 ? static_cast<int>(qMin<qint64>(secondsUntil, 60)) : 0;
}

} // namespace

DownloadJob::DownloadJob(QObject *parent)
    : QObject(parent),
      m_network(new QNetworkAccessManager(this)),
      m_stallTimer(new QTimer(this))
{
    m_network->setProxy(QNetworkProxy::applicationProxy());
    m_stallTimer->setInterval(60 * 1000);
    connect(m_stallTimer, &QTimer::timeout, this, [this] {
        if (!m_running || !m_reply || !m_reply->isRunning()) return;
        const bool stalled = m_activityTimer.isValid()
            && m_activityTimer.elapsed() > 15 * 60 * 1000;
        if (!stalled) return;
        m_stallAbort = true;
        emit logLine(tr("下載連續 15 分鐘沒有進度，正在中斷並準備重試。"));
        m_reply->abort();
    });
}

void DownloadJob::start(const Request &request)
{
    if (m_running) return;
    if (request.destinationPath.trimmed().isEmpty() || request.sources.isEmpty()) {
        emit finished(false, tr("下載工作缺少目標路徑或來源。"));
        return;
    }

    m_request = request;
    if (!QDir().mkpath(QFileInfo(m_request.destinationPath).absolutePath())) {
        emit finished(false, tr("無法建立下載目錄：%1")
                                 .arg(QDir::toNativeSeparators(QFileInfo(m_request.destinationPath).absolutePath())));
        return;
    }

    m_sourceIndex = 0;
    m_retryCount = 0;
    m_cancelled = false;
    m_stallAbort = false;
    m_running = true;
    m_partPath = m_request.destinationPath + QStringLiteral(".part");
    beginSource();
}

void DownloadJob::beginSource()
{
    if (!m_running) return;
    if (m_sourceIndex < 0 || m_sourceIndex >= m_request.sources.size()) {
        settle(false, m_lastError.isEmpty() ? tr("所有下載來源皆失敗。") : m_lastError);
        return;
    }

    cleanupReplyAndFile();
    m_lastError.clear();

    const Source source = m_request.sources.at(m_sourceIndex);
    if (!SecurityPolicy::isAllowedDownloadUrl(source.url)) {
        m_lastError = tr("下載來源不在允許清單中：%1").arg(source.url.host());
        retryOrAdvance(m_lastError, false);
        return;
    }

    qint64 existingBytes = QFileInfo::exists(m_partPath) ? QFileInfo(m_partPath).size() : 0;
    if (existingBytes < 0) existingBytes = 0;
    if (source.expectedSize >= 0 && existingBytes > source.expectedSize) {
        QFile::remove(m_partPath);
        existingBytes = 0;
    }

    m_resumeOffset = existingBytes;
    m_received = existingBytes;
    m_total = source.expectedSize > 0 ? source.expectedSize : 0;
    m_writePrepared = false;
    m_activityTimer.start();
    m_stallAbort = false;

    m_file = new QFile(m_partPath, this);
    if (!m_file->open(QIODevice::ReadWrite)) {
        const QString error = tr("無法建立下載檔案：%1").arg(QDir::toNativeSeparators(m_partPath));
        m_file->deleteLater();
        m_file = nullptr;
        m_lastError = error;
        retryOrAdvance(error, false);
        return;
    }

    QNetworkRequest request(source.url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("YumuStudio/2.0"));
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferNetwork);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::UserVerifiedRedirectPolicy);
    if (existingBytes > 0) {
        request.setRawHeader("Range", QByteArrayLiteral("bytes=")
                                          + QByteArray::number(existingBytes)
                                          + QByteArrayLiteral("-"));
    }

    emit logLine(tr("→ %1").arg(source.url.toString()));
    m_reply = m_network->get(request);
    if (!m_reply) {
        m_lastError = tr("無法啟動下載連線。");
        cleanupReplyAndFile();
        retryOrAdvance(m_lastError, true);
        return;
    }

    connect(m_reply, &QNetworkReply::redirected, this, [this](const QUrl &target) {
        if (!m_reply) return;
        const QUrl targetUrl = m_reply->url().resolved(target);
        if (SecurityPolicy::isAllowedRedirect(m_reply->url(), targetUrl)) {
            m_reply->redirectAllowed();
        } else {
            m_lastError = tr("下載被中斷：重定向目標 %1 不在允許清單中，已拒絕連線。")
                              .arg(targetUrl.host());
            m_reply->abort();
        }
    });

    connect(m_reply, &QNetworkReply::downloadProgress, this,
            [this](qint64 received, qint64 total) {
        const int status = m_reply
            ? m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()
            : 0;
        const bool resumedResponse = status == 206 && m_resumeOffset > 0;
        const qint64 absoluteReceived = resumedResponse ? m_resumeOffset + received : received;
        if (resumedResponse && total > 0) m_total = m_resumeOffset + total;
        else if (!resumedResponse && total > 0) m_total = total;
        m_received = absoluteReceived;
        m_activityTimer.restart();
        emit progress(m_received, qMax<qint64>(m_total, 1));
    });

    connect(m_reply, &QNetworkReply::readyRead, this, [this] {
        if (!m_reply || !m_file) return;
        prepareWritePosition(m_reply, m_file);
        const QByteArray data = m_reply->readAll();
        if (data.isEmpty()) return;
        if (m_file->write(data) != data.size()) {
            m_lastError = tr("寫入下載檔案失敗（磁碟空間不足或 IO 錯誤）：%1")
                              .arg(QDir::toNativeSeparators(m_file->fileName()));
            m_reply->abort();
            return;
        }
        m_received = m_file->pos();
        m_activityTimer.restart();
    });

    connect(m_reply, &QNetworkReply::finished, this, [this] {
        if (!m_running) return;

        QNetworkReply *reply = m_reply;
        QFile *file = m_file;
        if (reply && file) {
            prepareWritePosition(reply, file);
            const QByteArray remaining = reply->readAll();
            if (!remaining.isEmpty()) {
                if (file->write(remaining) != remaining.size()) {
                    m_lastError = tr("寫入下載檔案失敗（磁碟空間不足或 IO 錯誤）：%1")
                                      .arg(QDir::toNativeSeparators(file->fileName()));
                } else {
                    m_received = file->pos();
                }
            }
            file->flush();
            file->close();
        }

        const QNetworkReply::NetworkError networkError = reply
            ? reply->error() : QNetworkReply::UnknownNetworkError;
        const int status = reply
            ? reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : 0;
        const QString errorText = reply ? reply->errorString() : QString();
        const QUrl finalUrl = reply ? reply->url() : QUrl();
        const int retryAfter = retryAfterSeconds(reply);
        const bool wasStallAbort = m_stallAbort;
        const bool wasCancelled = m_cancelled;

        if (wasCancelled) {
            settle(false, tr("已由使用者取消。"));
            return;
        }

        if (!m_lastError.isEmpty()
            && (networkError == QNetworkReply::OperationCanceledError || !reply)) {
            const QString message = m_lastError;
            const bool retryable = isRetryableReplyError(reply) || wasStallAbort;
            cleanupReplyAndFile();
            retryOrAdvance(message, retryable, retryAfter);
            return;
        }

        if (status == 416 && !m_partPath.isEmpty()) {
            const qint64 partSize = QFileInfo(m_partPath).size();
            if (m_request.sources.at(m_sourceIndex).expectedSize == partSize) {
                QString verifyError;
                if (verifyCompletedFile(&verifyError)) {
                    QFile::remove(m_request.destinationPath);
                    if (QFile::rename(m_partPath, m_request.destinationPath)) {
                        m_partPath.clear();
                        settle(true, tr("下載完成：%1")
                                         .arg(QDir::toNativeSeparators(m_request.destinationPath)));
                    } else {
                        const QString message = tr("無法保存下載檔案：%1")
                                                    .arg(QDir::toNativeSeparators(m_request.destinationPath));
                        QFile::remove(m_partPath);
                        cleanupReplyAndFile();
                        retryOrAdvance(message, false, retryAfter);
                    }
                } else {
                    QFile::remove(m_partPath);
                    cleanupReplyAndFile();
                    retryOrAdvance(verifyError, false, retryAfter);
                }
                return;
            }
            // 416 with an unverifiable resume offset: without a known expected size we
            // cannot tell "already complete" from "stale partial", and the upstream file
            // may simply have been replaced by a shorter one (resolve/main is mutable).
            // Drop the partial and restart instead of re-sending the same bad Range.
            QFile::remove(m_partPath);
            cleanupReplyAndFile();
            retryOrAdvance(tr("伺服器拒絕續傳（HTTP 416），已丟棄殘留檔案並重新開始下載。"), true,
                           retryAfter);
            return;
        }

        if (networkError != QNetworkReply::NoError) {
            const QString message = wasStallAbort
                ? tr("下載逾時：%1").arg(errorText)
                : tr("下載失敗：%1").arg(errorText);
            const bool retryable = wasStallAbort || isRetryableReplyError(reply);
            m_lastError = message;
            cleanupReplyAndFile();
            retryOrAdvance(message, retryable, retryAfter);
            return;
        }

        if (!SecurityPolicy::isAllowedDownloadUrl(finalUrl)) {
            const QString message = tr("下載最終網址不在允許清單中：%1").arg(finalUrl.host());
            QFile::remove(m_partPath);
            cleanupReplyAndFile();
            retryOrAdvance(message, false, retryAfter);
            return;
        }

        if (m_lastError.isEmpty()) {
            QString verifyError;
            if (verifyCompletedFile(&verifyError)) {
                QFile::remove(m_request.destinationPath);
                if (QFile::rename(m_partPath, m_request.destinationPath)) {
                    m_partPath.clear();
                    settle(true, tr("下載完成：%1")
                                     .arg(QDir::toNativeSeparators(m_request.destinationPath)));
                    return;
                }
                m_lastError = tr("無法保存下載檔案：%1")
                                  .arg(QDir::toNativeSeparators(m_request.destinationPath));
            } else {
                m_lastError = verifyError;
                QFile::remove(m_partPath);
            }
        }

        const QString message = m_lastError;
        cleanupReplyAndFile();
        retryOrAdvance(message, false, retryAfter);
    });

    m_stallTimer->start();
    emit progress(m_received, qMax<qint64>(m_total, 1));
}

void DownloadJob::prepareWritePosition(QNetworkReply *reply, QFile *file)
{
    if (m_writePrepared || !reply || !file) return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 206 && m_resumeOffset > 0 && file->size() >= m_resumeOffset) {
        file->seek(m_resumeOffset);
    } else {
        file->resize(0);
        file->seek(0);
        m_resumeOffset = 0;
        m_received = 0;
    }
    m_writePrepared = true;
}

void DownloadJob::retryOrAdvance(const QString &message, bool retryable, int retryAfterSeconds)
{
    if (!m_running || m_cancelled) return;
    m_lastError = message;

    if (retryable && m_retryCount < m_request.maxRetriesPerSource) {
        ++m_retryCount;
        const int delay = retryDelayMs(m_retryCount, retryAfterSeconds);
        emit logLine(tr("%1；%2 毫秒後重試（第 %3 次）。")
                         .arg(message)
                         .arg(delay)
                         .arg(m_retryCount));
        QTimer::singleShot(delay, this, [this] {
            if (m_running) beginSource();
        });
        return;
    }

    if (m_sourceIndex + 1 < m_request.sources.size()) {
        const Source current = m_request.sources.at(m_sourceIndex);
        const Source next = m_request.sources.at(m_sourceIndex + 1);
        if (!sourceMatches(current, next)) QFile::remove(m_partPath);
        ++m_sourceIndex;
        m_retryCount = 0;
        beginSource();
        return;
    }

    settle(false, message, true);
}

bool DownloadJob::verifyCompletedFile(QString *error)
{
    const qint64 actualSize = QFileInfo::exists(m_partPath) ? QFileInfo(m_partPath).size() : -1;
    if (actualSize <= 0) {
        if (error) *error = tr("下載檔案為空或不存在。");
        return false;
    }

    const Source source = m_request.sources.at(m_sourceIndex);
    // The whole response body must have arrived: this is the replacement for the
    // Content-Length assertion the previous per-engine downloads performed, and
    // it also covers servers that send a short body without reporting an error.
    if (m_total > 0 && m_received != m_total) {
        if (error) {
            *error = tr("下載檔案大小不符（預期 %1，實際 %2）。").arg(m_total).arg(m_received);
        }
        return false;
    }

    if (source.expectedSize >= 0 && actualSize != source.expectedSize) {
        if (error) {
            *error = tr("下載檔案大小不符（預期 %1，實際 %2）。")
                         .arg(source.expectedSize).arg(actualSize);
        }
        return false;
    }

    const QString expectedHash = normalizedSha256(source.sha256);
    if (expectedHash.isEmpty()) {
        // Fail closed: a source that declares a digest we cannot parse must not
        // be installed unverified (that is how a mangled/truncated digest used to
        // silently disable the integrity check entirely).
        if (!source.sha256.trimmed().isEmpty()) {
            if (error) *error = tr("下載來源提供的 SHA-256 格式無法辨識，已拒絕安裝。");
            return false;
        }
    } else if (!SecurityPolicy::verifyFileSha256(m_partPath, expectedHash)) {
        if (error) *error = tr("下載檔案 SHA-256 校驗失敗。");
        return false;
    }

    return true;
}

void DownloadJob::settle(bool ok, const QString &message, bool removePartial)
{
    if (!m_running) return;
    m_running = false;
    m_stallTimer->stop();
    cleanupReplyAndFile();
    if (!ok && removePartial && !m_partPath.isEmpty()) QFile::remove(m_partPath);
    emit finished(ok, message);
}

void DownloadJob::cleanupReplyAndFile()
{
    if (m_reply) {
        m_reply->disconnect(this);
        if (m_reply->isRunning()) m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    if (m_file) {
        if (m_file->isOpen()) m_file->close();
        m_file->deleteLater();
        m_file = nullptr;
    }
}

void DownloadJob::cancel()
{
    if (!m_running) return;
    m_cancelled = true;
    if (m_reply && m_reply->isRunning()) {
        m_reply->abort();
        return;
    }
    settle(false, tr("已由使用者取消。"));
}

bool DownloadJob::sourceMatches(const Source &a, const Source &b)
{
    const QString hashA = normalizedSha256(a.sha256);
    const QString hashB = normalizedSha256(b.sha256);
    if (!hashA.isEmpty() || !hashB.isEmpty()) return hashA == hashB;
    return a.url == b.url;
}

QString DownloadJob::normalizedSha256(const QString &digest)
{
    QString value = digest.trimmed().toLower();
    if (value.startsWith(QLatin1String("sha256:"))) value = value.mid(7);
    if (value.size() != 64
        || !QRegularExpression(QStringLiteral("^[0-9a-f]{64}$")).match(value).hasMatch()) {
        return {};
    }
    return value;
}

int DownloadJob::retryDelayMs(int attempt, int retryAfterSeconds)
{
    if (retryAfterSeconds >= 0) return qBound(1000, retryAfterSeconds * 1000, 60 * 1000);
    const int boundedAttempt = qBound(1, attempt, 5);
    return qMin(30 * 1000, 1000 << (boundedAttempt - 1));
}
