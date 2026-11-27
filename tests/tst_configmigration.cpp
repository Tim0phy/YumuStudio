#include <QtTest>

#include "appconfig.h"

#include <QDir>
#include <QSettings>
#include <QStandardPaths>

class ConfigMigrationTest : public QObject {
    Q_OBJECT
private slots:
    void migratesLegacyWhisperSettings()
    {
        QStandardPaths::setTestModeEnabled(true);
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QDir(dir).removeRecursively();
        QVERIFY(QDir().mkpath(dir));
        {
            QSettings settings(QDir(dir).filePath(QStringLiteral("settings.ini")),
                               QSettings::IniFormat);
            settings.beginGroup(QStringLiteral("Whisper"));
            settings.setValue(QStringLiteral("modelId"), QStringLiteral("large-v3"));
            settings.setValue(QStringLiteral("language"), QStringLiteral("yue"));
            settings.setValue(QStringLiteral("computeDevice"), QStringLiteral("cuda"));
            settings.setValue(QStringLiteral("threads"), 8);
            settings.setValue(QStringLiteral("translate"), true);
            settings.setValue(QStringLiteral("useGlossary"), false);
            settings.setValue(QStringLiteral("customPrompt"), QStringLiteral("香港科技節目"));
            settings.endGroup();
            settings.beginGroup(QStringLiteral("Paths"));
            settings.setValue(QStringLiteral("model"), QStringLiteral("C:/old/model.bin"));
            settings.endGroup();
            settings.sync();
        }

        auto &config = AppConfig::instance();
        config.load();
        QCOMPARE(config.transcription.modelId, QStringLiteral("large-v3"));
        QCOMPARE(config.transcription.modelPath, QStringLiteral("C:/old/model.bin"));
        QCOMPARE(config.transcription.language, QStringLiteral("yue"));
        QCOMPARE(config.transcription.computeDevice, QStringLiteral("cuda"));
        QCOMPARE(config.transcription.threads, 8);
        QVERIFY(config.transcription.translate);
        QVERIFY(!config.transcription.useGlossary);
        QCOMPARE(config.transcription.customPrompt, QStringLiteral("香港科技節目"));

        config.transcription.modelId = QStringLiteral("whisper-large-v3-turbo:Q8_0");
        config.transcription.customPrompt = QStringLiteral("keep this prompt");
        config.save();
        QSettings saved(QDir(dir).filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
        QCOMPARE(saved.value(QStringLiteral("Transcription/modelId")).toString(),
                 QStringLiteral("whisper-large-v3-turbo:Q8_0"));
        QCOMPARE(saved.value(QStringLiteral("Transcription/customPrompt")).toString(),
                 QStringLiteral("keep this prompt"));
    }
};

QTEST_GUILESS_MAIN(ConfigMigrationTest)
#include "tst_configmigration.moc"
