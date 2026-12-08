#pragma once

// Pure math behind the preview scrubber's cue ticks: one subtle tick per
// subtitle start so the progress bar answers "where am I? what's ahead?"
// Header-only so tests can link just subtitlemodel.cpp.

#include <QVector>
#include <algorithm>
#include "subtitlemodel.h"

namespace PlaybackCues {

// Normalized 0..1 start positions of every subtitle entry, sorted ascending,
// clamped to the media duration, with near-duplicates merged (ticks closer
// than 0.2% of the timeline would overlap on any reasonable track width).
inline QVector<qreal> cueTickNorms(const SubtitleModel *model, qint64 durationMs) {
    QVector<qreal> starts;
    if (!model || durationMs <= 0) return starts;
    const int n = model->rowCount();
    starts.reserve(n);
    for (int i = 0; i < n; ++i)
        starts.append(qreal(qMax<qint64>(0, model->entryAt(i).startMs)));
    if (starts.isEmpty()) return starts;
    std::sort(starts.begin(), starts.end());
    QVector<qreal> ticks;
    ticks.reserve(starts.size());
    constexpr qreal kMinGap = 0.002;
    for (qreal s : starts) {
        const qreal t = qBound(0.0, s / qreal(durationMs), 1.0);
        if (!ticks.isEmpty() && t - ticks.last() < kMinGap) continue;
        ticks.append(t);
    }
    return ticks;
}

} // namespace PlaybackCues
