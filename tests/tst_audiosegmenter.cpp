#include <QtTest>

#include "audiosegmenter.h"

#include <QTemporaryDir>

#include <cmath>

class AudioSegmenterTest : public QObject {
    Q_OBJECT
private:
    static QVector<float> pattern()
    {
        constexpr int rate = 16000;
        QVector<float> samples(rate * 4, 0.0f);
        auto tone = [&](double from, double to) {
            const int first = int(from * rate);
            const int last = int(to * rate);
            for (int i = first; i < last; ++i)
                samples[i] = 0.2f * std::sin(2.0 * M_PI * 440.0 * i / rate);
        };
        tone(0.4, 1.2);
        tone(2.2, 3.0);
        return samples;
    }

private slots:
    void detectsSpeechRegions()
    {
        const auto regions = AudioSegmenter::detect(pattern(), 16000, 30.0);
        QCOMPARE(regions.size(), 2);
        QVERIFY(regions.first().startMs >= 150 && regions.first().startMs <= 550);
        QVERIFY(regions.first().endMs >= 1100 && regions.first().endMs <= 1450);
        QVERIFY(regions.last().startMs >= 2000 && regions.last().startMs <= 2350);
    }

    void splitsLongContinuousSpeech()
    {
        QVector<float> samples(16000 * 10);
        for (int i = 0; i < samples.size(); ++i) samples[i] = 0.1f * std::sin(i * 0.03);
        const auto regions = AudioSegmenter::detect(samples, 16000, 2.0);
        QCOMPARE(regions.size(), 5);
        for (const auto &region : regions)
            QVERIFY(region.endMs - region.startMs <= 3600);
    }

    void wavRoundTrip()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("region.wav");
        const QVector<float> samples = pattern();
        QString error;
        QVERIFY2(AudioSegmenter::writeWavRegion(path, samples, 16000, 400, 1200, &error),
                 qPrintable(error));

        QVector<float> loaded;
        int rate = 0;
        QVERIFY2(AudioSegmenter::readWav16Mono(path, &loaded, &rate, &error), qPrintable(error));
        QCOMPARE(rate, 16000);
        QCOMPARE(loaded.size(), 12800);
        QVERIFY(std::abs(loaded.at(4000) - samples.at(8000)) < 0.0001f);
    }

    void rejectsInvalidRegion()
    {
        QString error;
        QVERIFY(!AudioSegmenter::writeWavRegion("unused.wav", {}, 16000, 0, 100, &error));
    }
};

QTEST_GUILESS_MAIN(AudioSegmenterTest)
#include "tst_audiosegmenter.moc"
