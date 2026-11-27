#include "audiosegmenter.h"

#include <QDataStream>
#include <QFile>
#include <QFileInfo>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

quint32 readLe32(const char *p)
{
    return qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(p));
}
quint16 readLe16(const char *p)
{
    return qFromLittleEndian<quint16>(reinterpret_cast<const uchar *>(p));
}

void appendLe16(QByteArray &out, quint16 value)
{
    char buffer[2];
    qToLittleEndian(value, buffer);
    out.append(buffer, 2);
}
void appendLe32(QByteArray &out, quint32 value)
{
    char buffer[4];
    qToLittleEndian(value, buffer);
    out.append(buffer, 4);
}

} // namespace

bool AudioSegmenter::readWav16Mono(const QString &path, QVector<float> *samples,
                                   int *sampleRate, QString *error)
{
    if (!samples || !sampleRate) return false;
    samples->clear();
    *sampleRate = 0;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Cannot open WAV: %1").arg(path);
        return false;
    }
    const QByteArray bytes = file.readAll();
    if (bytes.size() < 44 || bytes.left(4) != "RIFF" || bytes.mid(8, 4) != "WAVE") {
        if (error) *error = QStringLiteral("Not a RIFF/WAVE file: %1").arg(path);
        return false;
    }

    int rate = 0;
    int channels = 0;
    int bits = 0;
    const char *pcm = nullptr;
    int pcmBytes = 0;

    qsizetype cursor = 12;
    while (cursor + 8 <= bytes.size()) {
        const char *chunk = bytes.constData() + cursor;
        const quint32 size = readLe32(chunk + 4);
        const qsizetype payload = cursor + 8;
        if (payload + size > bytes.size()) break;
        if (qstrncmp(chunk, "fmt ", 4) == 0 && size >= 16) {
            const char *fmt = bytes.constData() + payload;
            const quint16 format = readLe16(fmt);
            channels = readLe16(fmt + 2);
            rate = int(readLe32(fmt + 4));
            bits = readLe16(fmt + 14);
            if (format != 1 && format != 0xFFFE) {
                if (error) *error = QStringLiteral("WAV is not PCM.");
                return false;
            }
        } else if (qstrncmp(chunk, "data", 4) == 0) {
            pcm = bytes.constData() + payload;
            pcmBytes = int(size);
        }
        cursor = payload + size + (size & 1u);
    }

    if (!pcm || rate != 16000 || channels != 1 || bits != 16) {
        if (error) *error = QStringLiteral("Expected 16 kHz mono 16-bit WAV.");
        return false;
    }

    const int count = pcmBytes / 2;
    samples->resize(count);
    for (int i = 0; i < count; ++i) {
        const qint16 value = qFromLittleEndian<qint16>(
            reinterpret_cast<const uchar *>(pcm + i * 2));
        (*samples)[i] = float(value) / 32768.0f;
    }
    *sampleRate = rate;
    return true;
}

bool AudioSegmenter::writeWavRegion(const QString &path, const QVector<float> &samples,
                                    int sampleRate, qint64 startMs, qint64 endMs,
                                    QString *error)
{
    if (samples.isEmpty() || sampleRate <= 0 || endMs <= startMs) {
        if (error) *error = QStringLiteral("Invalid speech region.");
        return false;
    }
    const qint64 first = qBound<qint64>(0, startMs * sampleRate / 1000, samples.size());
    const qint64 last = qBound<qint64>(first, endMs * sampleRate / 1000, samples.size());
    if (last <= first) {
        if (error) *error = QStringLiteral("Speech region is outside the audio.");
        return false;
    }

    QByteArray pcm;
    pcm.reserve(int((last - first) * 2));
    for (qint64 i = first; i < last; ++i) {
        const float clamped = std::clamp(samples.at(int(i)), -1.0f, 1.0f);
        const qint16 value = static_cast<qint16>(std::lrint(clamped * 32767.0f));
        char buffer[2];
        qToLittleEndian(value, buffer);
        pcm.append(buffer, 2);
    }

    QByteArray header;
    header.append("RIFF", 4);
    appendLe32(header, quint32(36 + pcm.size()));
    header.append("WAVEfmt ", 8);
    appendLe32(header, 16);
    appendLe16(header, 1);
    appendLe16(header, 1);
    appendLe32(header, quint32(sampleRate));
    appendLe32(header, quint32(sampleRate * 2));
    appendLe16(header, 2);
    appendLe16(header, 16);
    header.append("data", 4);
    appendLe32(header, quint32(pcm.size()));

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("Cannot write WAV: %1").arg(path);
        return false;
    }
    if (file.write(header) != header.size() || file.write(pcm) != pcm.size()) {
        if (error) *error = QStringLiteral("Failed to write WAV: %1").arg(path);
        return false;
    }
    return true;
}

QVector<SpeechRegion> AudioSegmenter::detect(const QVector<float> &samples, int sampleRate,
                                             double maxRegionSeconds)
{
    QVector<SpeechRegion> regions;
    if (samples.isEmpty() || sampleRate <= 0) return regions;

    const int frameSize = qMax(1, int(sampleRate * 0.03));
    const int frameCount = (samples.size() + frameSize - 1) / frameSize;
    QVector<double> energy(frameCount, 0.0);
    double peak = 0.0;
    for (int frame = 0; frame < frameCount; ++frame) {
        const int begin = frame * frameSize;
        const int end = qMin(samples.size(), begin + frameSize);
        double sum = 0.0;
        for (int i = begin; i < end; ++i) sum += double(samples.at(i)) * samples.at(i);
        energy[frame] = end > begin ? std::sqrt(sum / (end - begin)) : 0.0;
        peak = qMax(peak, energy[frame]);
    }

    QVector<double> ordered = energy;
    std::sort(ordered.begin(), ordered.end());
    const int noiseCount = qMax(1, ordered.size() / 5);
    double noiseFloor = 0.0;
    for (int i = 0; i < noiseCount; ++i) noiseFloor += ordered.at(i);
    noiseFloor /= noiseCount;
    // The noise floor can itself be speech on a clip with no pauses; cap its
    // contribution so continuous dialogue still registers.
    const double threshold = std::max({0.008, peak * 0.08,
                                       std::min(noiseFloor * 2.5, peak * 0.35)});

    QVector<bool> voiced(frameCount, false);
    for (int i = 0; i < frameCount; ++i) voiced[i] = energy.at(i) >= threshold;

    const int gapFrames = qMax(1, int(0.24 / 0.03));
    const int shortFrames = qMax(1, int(0.18 / 0.03));
    for (int i = 0; i < voiced.size();) {
        if (voiced.at(i)) { ++i; continue; }
        int end = i;
        while (end < voiced.size() && !voiced.at(end)) ++end;
        if (i > 0 && end < voiced.size() && end - i <= gapFrames)
            std::fill(voiced.begin() + i, voiced.begin() + end, true);
        i = end;
    }

    QVector<SpeechRegion> raw;
    for (int i = 0; i < voiced.size();) {
        if (!voiced.at(i)) { ++i; continue; }
        int end = i;
        while (end < voiced.size() && voiced.at(end)) ++end;
        if (end - i >= shortFrames) {
            const qint64 pad = qint64(0.18 * sampleRate);
            SpeechRegion region;
            region.startMs = qMax<qint64>(0, (qint64(i) * frameSize - pad) * 1000 / sampleRate);
            region.endMs = qMin<qint64>(samples.size(), (qint64(end) * frameSize + pad))
                           * 1000 / sampleRate;
            raw << region;
        }
        i = end;
    }
    if (raw.isEmpty()) {
        if (peak <= 0.002) return regions;
        raw << SpeechRegion{0, samples.size() * 1000 / sampleRate};
    }

    const qint64 mergeGapMs = 450;
    for (const SpeechRegion &region : raw) {
        if (!regions.isEmpty() && region.startMs - regions.last().endMs <= mergeGapMs)
            regions.last().endMs = region.endMs;
        else
            regions << region;
    }

    QVector<SpeechRegion> split;
    const qint64 maxRegionMs = qMax<qint64>(1000, qint64(maxRegionSeconds * 1000));
    for (const SpeechRegion &merged : regions) {
        qint64 start = merged.startMs;
        while (merged.endMs - start > maxRegionMs) {
            const qint64 target = start + maxRegionMs;
            const qint64 searchStart = qMax(start + 4000, target - 1500);
            const qint64 searchEnd = qMin(merged.endMs - 1000, target + 1500);
            qint64 cut = target;
            if (searchStart < searchEnd) {
                int firstFrame = int(searchStart * sampleRate / 1000 / frameSize);
                int lastFrame = int(searchEnd * sampleRate / 1000 / frameSize);
                firstFrame = qBound(0, firstFrame, energy.size() - 1);
                lastFrame = qBound(firstFrame, lastFrame, energy.size() - 1);
                int quietFrame = firstFrame;
                for (int i = firstFrame; i <= lastFrame; ++i)
                    if (energy.at(i) < energy.at(quietFrame)) quietFrame = i;
                cut = qMax(start + 2000, qint64(quietFrame) * frameSize * 1000 / sampleRate);
            }
            if (cut <= start) cut = target;
            split << SpeechRegion{start, cut};
            start = cut;
        }
        if (merged.endMs > start) split << SpeechRegion{start, merged.endMs};
    }

    std::sort(split.begin(), split.end(), [](const SpeechRegion &a, const SpeechRegion &b) {
        return a.startMs < b.startMs;
    });
    return split;
}
