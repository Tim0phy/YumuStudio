#include <QtTest>

#include "subtitleeditor.h"
#include "subtitlemodel.h"

class SubtitleCoreTest : public QObject {
    Q_OBJECT
private slots:
    void parsesTimecodesStrictly()
    {
        bool ok = false;
        QCOMPARE(SubtitleEditor::displayToMs(QStringLiteral("00:01:02.345"), &ok), qint64(62345));
        QVERIFY(ok);
        QCOMPARE(SubtitleEditor::displayToMs(QStringLiteral("1:02,5"), &ok), qint64(62500));
        QVERIFY(ok);
        QCOMPARE(SubtitleEditor::displayToMs(QStringLiteral("abc"), &ok), qint64(0));
        QVERIFY(!ok);
        QCOMPARE(SubtitleEditor::displayToMs(QStringLiteral("00:99:00.000"), &ok), qint64(0));
        QVERIFY(!ok);
    }

    void batchAppendEmitsOnce()
    {
        SubtitleModel model;
        QSignalSpy spy(&model, &SubtitleModel::entriesChanged);
        QList<SubtitleEntry> entries;
        for (int i = 0; i < 50; ++i) {
            SubtitleEntry entry;
            entry.startMs = i * 1000;
            entry.endMs = entry.startMs + 800;
            entry.text = QStringLiteral("cue %1").arg(i);
            entries << entry;
        }
        model.appendEntries(entries);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(model.rowCount(), 50);
        QCOMPARE(model.entryAt(49).index, 50);
    }

    void undoRestoresRemovedCue()
    {
        SubtitleModel model;
        QList<SubtitleEntry> entries;
        SubtitleEntry first;
        first.startMs = 0;
        first.endMs = 1000;
        first.text = QStringLiteral("one");
        entries << first;
        SubtitleEntry second = first;
        second.startMs = 1000;
        second.endMs = 2000;
        second.text = QStringLiteral("two");
        entries << second;
        model.setEntries(entries);
        model.removeEntry(0);
        QCOMPARE(model.rowCount(), 1);
        QVERIFY(model.undo());
        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(model.entryAt(0).text, QStringLiteral("one"));
    }
};

QTEST_MAIN(SubtitleCoreTest)
#include "tst_subtitlecore.moc"
