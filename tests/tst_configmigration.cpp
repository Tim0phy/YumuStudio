#include <QtTest>

#include "appconfig.h"
#include "securitypolicy.h"

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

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
#ifdef Q_OS_MACOS
        QCOMPARE(config.transcription.computeDevice, QStringLiteral("auto"));
#else
        QCOMPARE(config.transcription.computeDevice, QStringLiteral("cuda"));
#endif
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

    void normalizesUnsupportedComputeDevice()
    {
        QStandardPaths::setTestModeEnabled(true);
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QVERIFY(QDir().mkpath(dir));
        const QString iniPath = QDir(dir).filePath(QStringLiteral("settings.ini"));

        {
            QSettings settings(iniPath, QSettings::IniFormat);
            settings.beginGroup(QStringLiteral("Transcription"));
#ifdef Q_OS_MACOS
            settings.setValue(QStringLiteral("computeDevice"), QStringLiteral("vulkan"));
#else
            settings.setValue(QStringLiteral("computeDevice"), QStringLiteral("metal"));
#endif
            settings.endGroup();
            settings.sync();
        }
        auto &config = AppConfig::instance();
        config.load();
        QCOMPARE(config.transcription.computeDevice, QStringLiteral("auto"));

        {
            QSettings settings(iniPath, QSettings::IniFormat);
            settings.beginGroup(QStringLiteral("Transcription"));
            settings.setValue(QStringLiteral("computeDevice"), QStringLiteral("standard"));
            settings.endGroup();
            settings.sync();
        }
        config.load();
        QCOMPARE(config.transcription.computeDevice, QStringLiteral("auto"));
    }

    void preservesProtectedSecretWhenLoadFails()
    {
#ifdef Q_OS_WIN
        QStandardPaths::setTestModeEnabled(true);
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QVERIFY(QDir().mkpath(dir));
        const QString iniPath = QDir(dir).filePath(QStringLiteral("settings.ini"));

        {
            QSettings settings(iniPath, QSettings::IniFormat);
            settings.setValue(QStringLiteral("Translation/apiKey"), QStringLiteral("dpapi:AAAA"));
            settings.setValue(QStringLiteral("Correction/apiKey"), QStringLiteral("dpapi:BBBB"));
            settings.sync();
        }

        auto &config = AppConfig::instance();
        config.load();
        QVERIFY(config.translation.apiKey.isEmpty());
        QVERIFY(config.correction.apiKey.isEmpty());

        // Unrelated save() must preserve the undecryptable stored secrets.
        config.save();
        {
            QSettings saved(iniPath, QSettings::IniFormat);
            QCOMPARE(saved.value(QStringLiteral("Translation/apiKey")).toString(),
                     QStringLiteral("dpapi:AAAA"));
            QCOMPARE(saved.value(QStringLiteral("Correction/apiKey")).toString(),
                     QStringLiteral("dpapi:BBBB"));
        }

        // Explicitly setting a new key overwrites the stored secret.
        config.translation.apiKey = QStringLiteral("sk-replacement");
        config.save();
        config.load();
        QCOMPARE(config.translation.apiKey, QStringLiteral("sk-replacement"));

        // Explicitly clearing the key after a successful load removes it.
        config.translation.apiKey.clear();
        config.save();
        {
            QSettings saved(iniPath, QSettings::IniFormat);
            QVERIFY(saved.value(QStringLiteral("Translation/apiKey")).toString().isEmpty());
        }
#else
        QSKIP("DPAPI secret-preservation test runs on Windows");
#endif
    }

    void securityPolicyTempRootAndSymlinks()
    {
        QTemporaryDir tempRoot;
        QVERIFY(tempRoot.isValid());
        QVERIFY(SecurityPolicy::isSafeTempRoot(tempRoot.path()));
        QVERIFY(!SecurityPolicy::isSafeTempRoot(QDir::rootPath()));

        QTemporaryDir staging;
        QVERIFY(staging.isValid());
        const QString regularPath = staging.filePath(QStringLiteral("libtranscribe.txt"));
        {
            QFile f(regularPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("ok");
        }
        QVERIFY(!SecurityPolicy::hasUnsafeSymlinks(staging.path()));

        // Absolute-target link inside staging must be rejected (breaks after rename).
        const QString linkPath = staging.filePath(QStringLiteral("bad_abs.lnk"));
        QVERIFY(QFile::link(regularPath, linkPath));
        QVERIFY(SecurityPolicy::hasUnsafeSymlinks(staging.path()));
    }
};

QTEST_GUILESS_MAIN(ConfigMigrationTest)
#include "tst_configmigration.moc"
