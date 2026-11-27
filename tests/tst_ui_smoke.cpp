#include <QtTest>

#include "appconfig.h"
#include "mainwindow.h"
#include "modelmanagerpage.h"
#include "settingsdialog.h"
#include "uilanguage.h"
#include "uitheme.h"
#include "waveformwidget.h"

#include <QDir>
#include <QFrame>
#include <QPushButton>
#include <QStandardPaths>
#include <QStackedWidget>

class UiSmokeTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        auto &config = AppConfig::instance();
        config.system.checkUpdates = false;
        config.update.enabled = false;
        UiTheme::applyTheme(qApp, QStringLiteral("light"));
        UiLanguage::installTranslator(qApp);
    }

    void mainWindowPagesRender()
    {
        MainWindow window;
        window.resize(1400, 900);
        window.show();
        QTest::qWait(120);

        const auto nav = window.findChildren<QPushButton *>(QStringLiteral("navButton"));
        QCOMPARE(nav.size(), 3);
        nav.at(1)->click();
        QTRY_VERIFY(window.findChild<ModelManagerPage *>() != nullptr);
        QTest::qWait(80);
        QVERIFY(window.grab().save(QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral("ui-models.png"))));

        nav.at(2)->click();
        QTRY_VERIFY(window.findChild<SettingsDialog *>() != nullptr);
        QTest::qWait(80);
        QVERIFY(window.grab().save(QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral("ui-settings.png"))));

        nav.at(0)->click();
        QTest::qWait(80);
        const auto cards = window.findChildren<QFrame *>(QStringLiteral("surfaceCard"));
        QVERIFY(cards.size() >= 3);

        QCOMPARE(UiTheme::timelineBg().name(), QStringLiteral("#f8f8fa"));
        QVERIFY(!UiTheme::styleSheet().isEmpty());
        auto *waveform = window.findChild<WaveformWidget *>();
        QVERIFY(waveform);
        const QColor waveformPixel = waveform->grab().toImage().pixelColor(10, 10);
        QVERIFY2(waveformPixel.name() == QStringLiteral("#f8f8fa"),
                 qPrintable(waveformPixel.name()));
        const QPixmap shot = window.grab();
        QVERIFY(!shot.isNull());
        const QPoint waveformOrigin = waveform->mapTo(&window, QPoint(20, 20));
        QCOMPARE(shot.toImage().pixelColor(waveformOrigin).name(), QStringLiteral("#f8f8fa"));
        const QString path = QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral("ui-smoke.png"));
        QVERIFY(shot.save(path));
        qInfo() << "UI smoke screenshot:" << path;
    }
};

QTEST_MAIN(UiSmokeTest)
#include "tst_ui_smoke.moc"
