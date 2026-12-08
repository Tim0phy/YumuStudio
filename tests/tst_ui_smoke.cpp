#include <QtTest>

#include "appconfig.h"
#include "mainwindow.h"
#include "modelmanagerpage.h"
#include "settingsdialog.h"
#include "uilanguage.h"
#include "uitheme.h"
#include "videopreview.h"
#include "waveformwidget.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFrame>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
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
        QTest::qWait(900);
        QVERIFY(window.grab().save(QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral("ui-models.png"))));

        nav.at(2)->click();
        QTRY_VERIFY(window.findChild<SettingsDialog *>() != nullptr);
        QTest::qWait(900);
        QVERIFY(window.grab().save(QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral("ui-settings.png"))));

        nav.at(0)->click();
        QTest::qWait(900); // let the spring page transition settle
        const auto cards = window.findChildren<QFrame *>(QStringLiteral("surfaceCard"));
        QVERIFY(cards.size() >= 3);

        QCOMPARE(UiTheme::timelineBg().name(), QStringLiteral("#ececf1"));
        QVERIFY(!UiTheme::styleSheet().isEmpty());
        auto *waveform = window.findChild<WaveformWidget *>();
        QVERIFY(waveform);
        const QColor waveformPixel = waveform->grab().toImage().pixelColor(10, 10);
        QVERIFY2(waveformPixel.name() == QStringLiteral("#ececf1"),
                 qPrintable(waveformPixel.name()));
        const QPixmap shot = window.grab();
        QVERIFY(!shot.isNull());
        const qreal dpr = shot.devicePixelRatio();
        const QPoint waveformOrigin = (QPointF(waveform->mapTo(&window, QPoint(20, 20))) * dpr).toPoint();
        QCOMPARE(shot.toImage().pixelColor(waveformOrigin).name(), QStringLiteral("#ececf1"));
        const QString path = QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral("ui-smoke.png"));
        QVERIFY(shot.save(path));
        qInfo() << "UI smoke screenshot:" << path;
    }

    void videoPreviewHoverTimePopupIsTopLevel()
    {
        VideoPreview preview;
        preview.resize(640, 360);
        preview.show();
        QTest::qWait(50);

        auto *hoverPopup = preview.findChild<QWidget *>(QStringLiteral("hoverTimePopup"));
        QVERIFY(hoverPopup != nullptr);
        QVERIFY(hoverPopup->isWindow());
        QVERIFY(hoverPopup->windowFlags().testFlag(Qt::Tool));
        QVERIFY(hoverPopup->windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(hoverPopup->windowFlags().testFlag(Qt::WindowTransparentForInput));
        QVERIFY(hoverPopup->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(hoverPopup->testAttribute(Qt::WA_TransparentForMouseEvents));

        preview.hide();
        QTest::qWait(20);
        QVERIFY(!hoverPopup->isVisible());
    }

    void videoPreviewModeSwitchPreservesHiddenOverlay()
    {
        VideoPreview preview;
        preview.resize(640, 360);
        preview.setHardwarePreview(false);
        preview.setHardwarePreview(true);
        preview.setHardwarePreview(false);
        for (QWidget *child : preview.findChildren<QWidget *>()) {
            if (child->isWindow()) QVERIFY(!child->isVisible());
        }
    }

    void waveformScrubEmitsLifecycle()
    {
        SubtitleModel model;
        WaveformWidget wf;
        wf.setModel(&model);
        wf.setDurationMs(10000);
        wf.resize(400, 140);
        wf.show();
        QTest::qWait(30);

        QSignalSpy startedSpy(&wf, &WaveformWidget::scrubStarted);
        QSignalSpy movedSpy(&wf, &WaveformWidget::scrubMoved);
        QSignalSpy endedSpy(&wf, &WaveformWidget::scrubEnded);

        QTest::mousePress(&wf, Qt::LeftButton, Qt::NoModifier, QPoint(100, 40));
        QTest::mouseMove(&wf, QPoint(220, 40));
        QTest::mouseRelease(&wf, Qt::LeftButton, Qt::NoModifier, QPoint(220, 40));

        QCOMPARE(startedSpy.count(), 1);
        QVERIFY(movedSpy.count() >= 2);
        QCOMPARE(endedSpy.count(), 1);
        QVERIFY(!wf.grab().isNull());
    }

    void settingsPageCancelAndSaveKeepPageVisible()
    {
        MainWindow window;
        window.resize(1280, 820);
        window.show();
        QTest::qWait(100);

        const auto nav = window.findChildren<QPushButton *>(QStringLiteral("navButton"));
        QCOMPARE(nav.size(), 3);
        nav.at(2)->click();

        SettingsDialog *settings = nullptr;
        QTRY_VERIFY((settings = window.findChild<SettingsDialog *>()) != nullptr);
        QVERIFY(!settings->isWindow());
        QTRY_VERIFY(settings->isVisible());

        settings->showPage(SettingsDialog::TranscriptionPageIndex);
        QCOMPARE(settings->currentPage(), int(SettingsDialog::TranscriptionPageIndex));

        auto *buttonBox = settings->findChild<QDialogButtonBox *>();
        QVERIFY(buttonBox != nullptr);
        QPushButton *cancelBtn = buttonBox->button(QDialogButtonBox::Cancel);
        QPushButton *saveBtn = buttonBox->button(QDialogButtonBox::Save);
        QVERIFY(cancelBtn != nullptr);
        QVERIFY(saveBtn != nullptr);

        QSpinBox *threadsSpin = nullptr;
        for (QSpinBox *spin : settings->findChildren<QSpinBox *>()) {
            if (spin->maximum() == 128) {
                threadsSpin = spin;
                break;
            }
        }
        QVERIFY(threadsSpin != nullptr);

        QComboBox *langCombo = nullptr;
        for (QComboBox *combo : settings->findChildren<QComboBox *>()) {
            if (combo->count() == 2
                && combo->itemData(0).toString() == QStringLiteral("zh")
                && combo->itemData(1).toString() == QStringLiteral("en")) {
                langCombo = combo;
                break;
            }
        }
        QVERIFY(langCombo != nullptr);

        const int originalThreads = AppConfig::instance().transcription.threads;
        const int editedThreads = (originalThreads == 4) ? 6 : 4;
        const QString originalLanguage = AppConfig::instance().system.language;

        // Cancel discards edits and keeps the Settings page visible on the same subpage.
        threadsSpin->setValue(editedThreads);
        cancelBtn->click();
        QTest::qWait(50);
        QVERIFY(settings->isVisible());
        QCOMPARE(settings->currentPage(), int(SettingsDialog::TranscriptionPageIndex));
        QCOMPARE(settings->transcriptionSettings().threads, originalThreads);
        QCOMPARE(AppConfig::instance().transcription.threads, originalThreads);

        // Escape does not dismiss or wipe unsaved edits on the embedded page.
        threadsSpin->setValue(editedThreads);
        QTest::keyClick(settings, Qt::Key_Escape);
        QTest::qWait(50);
        QVERIFY(settings->isVisible());
        QCOMPARE(settings->transcriptionSettings().threads, editedThreads);

        // Save persists edits and keeps the Settings page visible.
        saveBtn->click();
        QTest::qWait(50);
        QVERIFY(settings->isVisible());
        QCOMPARE(AppConfig::instance().transcription.threads, editedThreads);

        // Restore original threads value.
        threadsSpin->setValue(originalThreads);
        saveBtn->click();
        QTest::qWait(50);
        QCOMPARE(AppConfig::instance().transcription.threads, originalThreads);

        // Changing UI language recreates the Settings page while keeping it visible on the same subpage.
        const int nextLangIndex = (langCombo->currentIndex() == 0) ? 1 : 0;
        QPointer<SettingsDialog> oldSettings(settings);
        langCombo->setCurrentIndex(nextLangIndex);
        saveBtn->click();
        QTRY_VERIFY(oldSettings.isNull());

        SettingsDialog *recreated = window.findChild<SettingsDialog *>();
        QVERIFY(recreated != nullptr);
        QTRY_VERIFY(recreated->isVisible());
        QCOMPARE(recreated->currentPage(), int(SettingsDialog::TranscriptionPageIndex));

        // Restore original UI language.
        QComboBox *recreatedLangCombo = nullptr;
        for (QComboBox *combo : recreated->findChildren<QComboBox *>()) {
            if (combo->count() == 2
                && combo->itemData(0).toString() == QStringLiteral("zh")
                && combo->itemData(1).toString() == QStringLiteral("en")) {
                recreatedLangCombo = combo;
                break;
            }
        }
        QVERIFY(recreatedLangCombo != nullptr);
        auto *recreatedButtons = recreated->findChild<QDialogButtonBox *>();
        QVERIFY(recreatedButtons != nullptr);
        QPointer<SettingsDialog> midSettings(recreated);
        recreatedLangCombo->setCurrentIndex(qMax(0, recreatedLangCombo->findData(originalLanguage)));
        recreatedButtons->button(QDialogButtonBox::Save)->click();
        QTRY_VERIFY(midSettings.isNull());
        QTRY_VERIFY(window.findChild<SettingsDialog *>() != nullptr);
        QVERIFY(window.findChild<SettingsDialog *>()->isVisible());
    }
};

QTEST_MAIN(UiSmokeTest)
#include "tst_ui_smoke.moc"
