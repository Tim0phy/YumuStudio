#include <QtTest>

#include "appconfig.h"
#include "transcriptionengine.h"

#include <QSignalSpy>
#include <QStandardPaths>

class EngineIntegrationTest : public QObject {
    Q_OBJECT
private slots:
    void realRuntimeProducesTimedEntries()
    {
        const QString runtime = qEnvironmentVariable("YUMU_TEST_RUNTIME");
        const QString model = qEnvironmentVariable("YUMU_TEST_MODEL");
        const QString media = qEnvironmentVariable("YUMU_TEST_MEDIA");
        const QString runner = qEnvironmentVariable("YUMU_TEST_RUNNER");
        if (runtime.isEmpty() || model.isEmpty() || media.isEmpty() || runner.isEmpty())
            QSKIP("Set YUMU_TEST_RUNTIME, YUMU_TEST_MODEL, YUMU_TEST_MEDIA and YUMU_TEST_RUNNER.");

        QStandardPaths::setTestModeEnabled(true);
        auto &config = AppConfig::instance();
        config.system.useCustomTemp = false;
        config.paths.ffmpegPath = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
        if (config.paths.ffmpegPath.isEmpty())
            config.paths.ffmpegPath = qEnvironmentVariable("YUMU_TEST_FFMPEG");
        QVERIFY2(!config.paths.ffmpegPath.isEmpty(), "ffmpeg is required for this integration test");

        TranscriptionJob job;
        job.modelPath = model;
        job.cliPath = runner;
        job.runtimeDir = runtime;
        job.language = QStringLiteral("en");
        job.computeDevice = QStringLiteral("cpu");
        job.threads = 2;
        job.useGlossary = false;
        job.nativeTimestamps = true;

        TranscriptionEngine engine;
        QSignalSpy entriesSpy(&engine, &TranscriptionEngine::entriesReady);
        QSignalSpy finishedSpy(&engine, &TranscriptionEngine::finished);
        engine.transcribe(media, job);
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0, 60000);
        QCOMPARE(finishedSpy.takeFirst().at(0).toBool(), true);
        QVERIFY(entriesSpy.count() > 0);

        QList<SubtitleEntry> entries;
        for (const QList<QVariant> &args : entriesSpy)
            entries << qvariant_cast<QList<SubtitleEntry>>(args.at(0));
        QVERIFY(!entries.isEmpty());
        QVERIFY(entries.first().startMs < 1000);
        QVERIFY(entries.last().endMs > 5000);
        bool textFound = false;
        for (const SubtitleEntry &entry : entries)
            if (entry.text.contains(QStringLiteral("Americans"), Qt::CaseInsensitive)) textFound = true;
        QVERIFY(textFound);
    }
};

QTEST_GUILESS_MAIN(EngineIntegrationTest)
#include "tst_engine_integration.moc"
