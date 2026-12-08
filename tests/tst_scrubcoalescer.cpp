#include <QtTest>
#include "scrubcoalescer.h"

class ScrubCoalescerTest : public QObject {
    Q_OBJECT
private slots:
    void dispatchesFirstAndCoalescesBurst()
    {
        ScrubCoalescer c;
        c.begin();
        QVERIFY(c.isActive());

        auto r0 = c.request(1000, 0);
        QVERIFY(r0.has_value());
        QCOMPARE(*r0, qint64(1000));
        QVERIFY(c.isInFlight());

        // Rapid burst within min interval while in flight collapses to newest target.
        QVERIFY(!c.request(1100, 10).has_value());
        QVERIFY(!c.request(1250, 20).has_value());
        QVERIFY(!c.request(1400, 30).has_value());

        // Frame arrives early (before kMinIntervalMs): clears in-flight, waits for timer.
        QVERIFY(!c.onFrameArrived(35).has_value());
        QVERIFY(!c.isInFlight());
        QCOMPARE(c.nextDelayMs(35), qint64(15));

        // Timer fires once min interval elapses: dispatches latest target (1400).
        auto r1 = c.onTimerTick(50);
        QVERIFY(r1.has_value());
        QCOMPARE(*r1, qint64(1400));
        QVERIFY(c.isInFlight());
    }

    void frameArrivedDispatchesNextAfterInterval()
    {
        ScrubCoalescer c;
        c.begin();
        QCOMPARE(c.request(500, 100), std::optional<qint64>(500));
        QVERIFY(!c.request(900, 120).has_value());

        // Frame arrives after kMinIntervalMs (50ms) -> immediately dispatches 900.
        auto next = c.onFrameArrived(155);
        QVERIFY(next.has_value());
        QCOMPARE(*next, qint64(900));
        QVERIFY(c.isInFlight());
    }

    void watchdogUnblocksStalledInFlightSeek()
    {
        ScrubCoalescer c;
        c.begin();
        QCOMPARE(c.request(200, 0), std::optional<qint64>(200));
        QVERIFY(!c.request(800, 20).has_value());

        // Before watchdog (140ms), timer tick does not dispatch.
        QVERIFY(!c.onTimerTick(100).has_value());
        QVERIFY(c.isInFlight());

        // At watchdog expiry, unblocks and dispatches queued target 800.
        auto next = c.onTimerTick(ScrubCoalescer::kInFlightWatchdogMs);
        QVERIFY(next.has_value());
        QCOMPARE(*next, qint64(800));
    }

    void endFlushesUnsettledTargetAndSkipsDuplicate()
    {
        ScrubCoalescer c;
        c.begin();
        QCOMPARE(c.request(100, 0), std::optional<qint64>(100));
        QCOMPARE(c.onFrameArrived(60), std::nullopt);
        QVERIFY(!c.isInFlight());

        // Settled on 100 and not in flight -> ending on 100 needs no extra seek.
        QCOMPARE(c.end(100), std::nullopt);
        QVERIFY(!c.isActive());

        // If ending on a different position or while in flight, flush final position.
        c.begin();
        QCOMPARE(c.request(200, 100), std::optional<qint64>(200));
        QCOMPARE(c.end(200), std::optional<qint64>(200)); // still in flight

        c.begin();
        QCOMPARE(c.request(300, 200), std::optional<qint64>(300));
        QCOMPARE(c.onFrameArrived(260), std::nullopt);
        QCOMPARE(c.end(350), std::optional<qint64>(350)); // moved since last dispatch
    }

    void deduplicatesAndResets()
    {
        ScrubCoalescer c;
        c.begin();
        QCOMPARE(c.request(400, 0), std::optional<qint64>(400));
        QCOMPARE(c.onFrameArrived(60), std::nullopt);
        // Same position again should not re-seek.
        QCOMPARE(c.request(400, 120), std::nullopt);
        QVERIFY(!c.isInFlight());

        c.reset(400);
        QVERIFY(!c.isActive());
        QVERIFY(!c.isInFlight());
    }
};

QTEST_MAIN(ScrubCoalescerTest)
#include "tst_scrubcoalescer.moc"
