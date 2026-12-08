#include <QtTest/QtTest>
#include "playbackcues.h"

// Cue-tick math for the preview scrubber: normalization against the media
// duration, clamping of entries past the end, ordering of unsorted models,
// and de-duplication of starts that would land within 0.2% of each other.
// Pure function — the test links only subtitlemodel.cpp.

class ScrubberCuesTest : public QObject {
    Q_OBJECT
private slots:
    void nullModelAndInvalidDurationYieldNoTicks();
    void normalizesAgainstDuration();
    void clampsBeyondDurationAndSorts();
    void mergesNearDuplicates();
};

void ScrubberCuesTest::nullModelAndInvalidDurationYieldNoTicks()
{
    SubtitleModel model;
    model.appendEntry(SubtitleEntry{});
    QVERIFY(PlaybackCues::cueTickNorms(nullptr, 60'000).isEmpty());
    QVERIFY(PlaybackCues::cueTickNorms(&model, 0).isEmpty());
    QVERIFY(PlaybackCues::cueTickNorms(&model, -1).isEmpty());
}

void ScrubberCuesTest::normalizesAgainstDuration()
{
    SubtitleModel model;
    auto e1 = SubtitleEntry{};
    e1.startMs = 0;
    auto e2 = SubtitleEntry{};
    e2.startMs = 30'000;
    auto e3 = SubtitleEntry{};
    e3.startMs = 60'000;
    model.appendEntries({e1, e2, e3});

    const QVector<qreal> ticks = PlaybackCues::cueTickNorms(&model, 90'000);
    QCOMPARE(ticks.size(), 3);
    QCOMPARE(ticks.at(0), 0.0);
    QVERIFY(qFuzzyCompare(ticks.at(1), 1.0 / 3.0));
    QVERIFY(qFuzzyCompare(ticks.at(2), 2.0 / 3.0));
}

void ScrubberCuesTest::clampsBeyondDurationAndSorts()
{
    SubtitleModel model;
    auto late = SubtitleEntry{};
    late.startMs = 120'000;                    // past the media end
    auto early = SubtitleEntry{};
    early.startMs = 10'000;
    // Append out of order: the tick ruler must stay monotonic regardless of
    // how the editor currently sorts rows.
    model.appendEntries({late, early});

    const QVector<qreal> ticks = PlaybackCues::cueTickNorms(&model, 60'000);
    QCOMPARE(ticks.size(), 2);
    QVERIFY(ticks.at(0) <= ticks.at(1));
    QVERIFY(qFuzzyCompare(ticks.at(0), 1.0 / 6.0));
    QCOMPARE(ticks.at(1), 1.0);                // clamped to the end
}

void ScrubberCuesTest::mergesNearDuplicates()
{
    SubtitleModel model;
    auto a = SubtitleEntry{};
    a.startMs = 10'000;
    auto b = SubtitleEntry{};
    b.startMs = 10'100;                        // 0.1% away on a 100 s clip
    auto c = SubtitleEntry{};
    c.startMs = 20'000;
    model.appendEntries({a, b, c});

    const QVector<qreal> ticks = PlaybackCues::cueTickNorms(&model, 100'000);
    QCOMPARE(ticks.size(), 2);                 // 10.0s and 10.1s share a tick
    QVERIFY(qFuzzyCompare(ticks.at(0), 0.10));
    QCOMPARE(ticks.at(1), 0.20);
}

QTEST_MAIN(ScrubberCuesTest)
#include "tst_scrubbercues.moc"
