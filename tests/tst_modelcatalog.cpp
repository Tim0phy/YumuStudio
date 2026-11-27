#include <QtTest>

#include "modelcatalog.h"

#include <QFile>
#include <QStandardPaths>

class ModelCatalogTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QFile::remove(ModelCatalog::cachePath());
    }

    void loadsAllPublishedAsrModels()
    {
        QString error;
        const auto models = ModelCatalog::models(&error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(models.size() >= 40);

        bool whisper = false;
        bool funAsr = false;
        for (const auto &model : models) {
            if (model.variant == QLatin1String("whisper-large-v3-turbo")) {
                whisper = true;
                QVERIFY(model.supportsTimestamps);
                QVERIFY(model.languages.contains(QStringLiteral("yue")));
                QCOMPARE(model.recommendedQuant(), QStringLiteral("Q8_0"));
                QVERIFY(model.downloadUrl(QStringLiteral("Q8_0"))
                            .contains(QStringLiteral("huggingface.co")));
            }
            if (model.variant == QLatin1String("fun-asr-nano-2512")) {
                funAsr = true;
                QVERIFY(!model.supportsTimestamps);
                QVERIFY(model.maxAudioSeconds <= 0 || model.maxAudioSeconds > 3600);
            }
        }
        QVERIFY(whisper);
        QVERIFY(funAsr);
    }

    void unknownModelIsEmpty()
    {
        QString error;
        QVERIFY(ModelCatalog::find(QStringLiteral("does-not-exist"), &error).variant.isEmpty());
    }

    void displayNamesCoverUiLanguages()
    {
        QCOMPARE(ModelCatalog::languageDisplayName(QStringLiteral("yue")), QStringLiteral("廣東話"));
        QCOMPARE(ModelCatalog::languageDisplayName(QStringLiteral("en")), QStringLiteral("English"));
    }
};

QTEST_GUILESS_MAIN(ModelCatalogTest)
#include "tst_modelcatalog.moc"
