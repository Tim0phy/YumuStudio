#pragma once

#include <QString>
#include <QVector>

struct SpeechRegion {
    qint64 startMs = 0;
    qint64 endMs = 0;
};

// Small, dependency-free speech region detector for 16 kHz mono PCM. It is a
// deliberate lightweight VAD, not an acoustic model: it filters silence so a
// non-timestamp ASR model can decode bounded regions.
class AudioSegmenter {
public:
    static bool readWav16Mono(const QString &path, QVector<float> *samples,
                              int *sampleRate, QString *error);
    static bool writeWavRegion(const QString &path, const QVector<float> &samples,
                               int sampleRate, qint64 startMs, qint64 endMs,
                               QString *error);
    static QVector<SpeechRegion> detect(const QVector<float> &samples, int sampleRate,
                                        double maxRegionSeconds = 30.0);
};
