#include <QtTest>

#include "transcribeprotocol.h"

class TranscribeProtocolTest : public QObject {
    Q_OBJECT
private slots:
    void parsesHeaderAndSegments()
    {
        TranscribeProtocol::Result result;
        bool ignored = false;
        QString error;
        QVERIFY(TranscribeProtocol::parseResultLine(
            R"({"type":"batch_header","load_ms":12.5})", &result, &ignored, &error));
        QVERIFY(ignored);

        QVERIFY(TranscribeProtocol::parseResultLine(
            R"({"file":"a.wav","text":"Hello world","segments":[{"t0_ms":100,"t1_ms":900,"text":"Hello "},{"t0_ms":900,"t1_ms":1600,"text":"world"}],"mel_ms":1,"encode_ms":2,"decode_ms":3})",
            &result, &ignored, &error));
        QVERIFY(!ignored);
        QCOMPARE(result.text, QStringLiteral("Hello world"));
        QCOMPARE(result.segments.size(), 2);
        QCOMPARE(result.segments.first().startMs, 100);

        const auto entries = TranscribeProtocol::toEntries(result, 0, 0, 3000, true, &error);
        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries.at(1).startMs, 900);
        QCOMPARE(entries.at(1).text, QStringLiteral("world"));
        QVERIFY(error.isEmpty());
    }

    void appliesRegionOffsetWhenModelHasNoTimestamps()
    {
        TranscribeProtocol::Result result;
        result.file = QStringLiteral("chunk.wav");
        result.text = QStringLiteral("一句字幕");
        result.resultPresent = true;

        QString error;
        const auto entries = TranscribeProtocol::toEntries(result, 0, 12000, 18000, false, &error);
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.first().startMs, qint64(12000));
        QCOMPARE(entries.first().endMs, qint64(18000));
        QCOMPARE(entries.first().text, QStringLiteral("一句字幕"));
    }

    void keepsPartialResultAndSurfacesWarning()
    {
        TranscribeProtocol::Result result;
        result.file = QStringLiteral("a.wav");
        result.text = QStringLiteral("partial");
        result.resultPresent = true;
        result.error = QStringLiteral("output truncated");

        QString error;
        const auto entries = TranscribeProtocol::toEntries(result, 0, 0, 1000, false, &error);
        QCOMPARE(entries.size(), 1);
        QCOMPARE(error, QStringLiteral("output truncated"));
    }

    void rejectsInvalidJson()
    {
        TranscribeProtocol::Result result;
        bool ignored = false;
        QString error;
        QVERIFY(!TranscribeProtocol::parseResultLine("not json", &result, &ignored, &error));
        QVERIFY(!error.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TranscribeProtocolTest)
#include "tst_transcribeprotocol.moc"
