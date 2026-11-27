#pragma once

#include "subtitlemodel.h"

#include <QByteArray>
#include <QList>
#include <QString>

// Parsed output of one yumu-transcribe --batch-jsonl result line.
namespace TranscribeProtocol {

struct Segment {
    qint64 startMs = 0;
    qint64 endMs = 0;
    QString text;
};

struct Result {
    QString file;
    QString text;
    QList<Segment> segments;
    QString error;
    bool resultPresent = false;
};

// Returns false only when the line is malformed JSON. Batch header lines and
// blank lines return true with `ignored` set.
bool parseResultLine(const QByteArray &line, Result *result, bool *ignored, QString *error);

// Converts a result to subtitle entries. When the model returns no native
// timestamps, the text is placed inside [regionStartMs, regionEndMs) and then
// refined into readable cues by the caller.
QList<SubtitleEntry> toEntries(const Result &result, qint64 offsetMs,
                               qint64 regionStartMs, qint64 regionEndMs,
                               bool hasNativeTimestamps, QString *error);

} // namespace TranscribeProtocol
