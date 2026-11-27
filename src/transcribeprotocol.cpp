#include "transcribeprotocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

namespace TranscribeProtocol {

bool parseResultLine(const QByteArray &line, Result *result, bool *ignored, QString *error)
{
    if (result) *result = Result{};
    if (ignored) *ignored = false;
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty()) {
        if (ignored) *ignored = true;
        return true;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(trimmed, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) *error = QStringLiteral("Invalid transcribe JSONL: %1").arg(parseError.errorString());
        return false;
    }

    const QJsonObject object = document.object();
    if (object.value(QStringLiteral("type")).toString() == QLatin1String("batch_header")) {
        if (ignored) *ignored = true;
        return true;
    }

    Result parsed;
    parsed.file = object.value(QStringLiteral("file")).toString();
    parsed.text = object.value(QStringLiteral("text")).toString();
    parsed.error = object.value(QStringLiteral("error")).toString();
    parsed.resultPresent = object.contains(QStringLiteral("text"));

    for (const QJsonValue &value : object.value(QStringLiteral("segments")).toArray()) {
        const QJsonObject row = value.toObject();
        Segment segment;
        segment.startMs = row.value(QStringLiteral("t0_ms")).toVariant().toLongLong();
        segment.endMs = row.value(QStringLiteral("t1_ms")).toVariant().toLongLong();
        segment.text = row.value(QStringLiteral("text")).toString().trimmed();
        if (!segment.text.isEmpty() && segment.endMs > segment.startMs) {
            parsed.segments.append(segment);
        }
    }

    if (result) *result = parsed;
    return true;
}

QList<SubtitleEntry> toEntries(const Result &result, qint64 offsetMs,
                               qint64 regionStartMs, qint64 regionEndMs,
                               bool hasNativeTimestamps, QString *error)
{
    QList<SubtitleEntry> entries;
    if (!result.error.isEmpty() && !result.resultPresent) {
        if (error) *error = result.error;
        return entries;
    }
    if (!result.error.isEmpty()) {
        // OUTPUT_TRUNCATED / OUTPUT_REPETITION carry useful partial text. The
        // caller surfaces the warning, but the partial cue is still kept.
        if (error) *error = result.error;
    }

    if (hasNativeTimestamps && !result.segments.isEmpty()) {
        for (const Segment &segment : result.segments) {
            SubtitleEntry entry;
            entry.startMs = qMax<qint64>(0, segment.startMs + offsetMs);
            entry.endMs = qMax(entry.startMs + 1, segment.endMs + offsetMs);
            entry.text = segment.text.trimmed();
            if (!entry.text.isEmpty()) entries << entry;
        }
        return entries;
    }

    const QString text = result.text.trimmed();
    if (text.isEmpty()) return entries;

    const qint64 start = qMax<qint64>(0, regionStartMs + offsetMs);
    const qint64 end = qMax(start + 1, regionEndMs + offsetMs);
    SubtitleEntry entry;
    entry.startMs = start;
    entry.endMs = end;
    entry.text = text;
    entries << entry;
    return entries;
}

} // namespace TranscribeProtocol
