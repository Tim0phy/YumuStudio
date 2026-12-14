#pragma once

#include <QMainWindow>
#include <cstdint>
#include <QPointer>
#include <QProgressBar>
#include <QLabel>
#include <QStackedWidget>
#include "subtitlemodel.h"
#include "transcriptionengine.h"
#include "translationengine.h"
#include "subtitlecorrectionengine.h"
#include "appupdatechecker.h"
#include "appupdateinstaller.h"
#include "ffmpegexporter.h"
#include "translationpreviewdialog.h"
#include "glossary.h"

class VideoPreview;
class WaveformWidget;
class SubtitleEditor;
class SubtitleStyleCard;
class GlossaryCard;
class PromptCard;
class SettingsDialog;
class ModelManagerPage;
class UpdateDialog;
class QPushButton;
class QToolButton;
class QMenu;
class QAction;
class QComboBox;
class QFrame;
class QSplitter;
class LocalModelManager;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
    void openVideo();
    void importSRT();
    void exportSRT();
    void startTranscription();
    void stopTranscription();
    void startTranslation();
    void showTranslationPreview();
    void startSubtitleCorrection();
    void onSubtitleCorrected(int index, QString text);
    void onCorrectionFinished(bool ok, const QString &err);
    void checkForUpdatesManually();
    void showUpdateDialog();
    void onAppUpdateCheckFinished(bool ok, bool updateAvailable, bool manual,
                                  const AppReleaseInfo &release,
                                  const QString &error);
    void startExport();
    void startAdvancedExport();
    void openSettings();
    void openModels();
    void openSmartSplit();
    void openCutAlign();
    void ensureRuntimeBackend();
    void onEntriesReady(const QList<SubtitleEntry> &entries);
    void onTranscriptionProgress(int pct, const QString &message);
    void onTranscriptionFinished(bool ok, const QString &err);
    void onTranslationBatch(int startIdx, QStringList translations);
    void onExportFinished(bool ok, const QString &err);

private:
    void buildUI();
    QWidget *buildSidebar();
    QWidget *buildTopBar();
    QWidget *buildWorkspace();
    void createSettingsPage();
    void connectSignals();
    void refreshChromeIcons();
    void retranslateUi();
    void refreshLanguageChoices();
    void updateStatusBar(const QString &msg);
    void setStatusDot(const char *state);
    void setProgress(int pct, const QString &msg);
    void updateTaskPowerRequest(bool active);
    void beginTask();
    void endTask();
    bool hasActiveTask() const;
    void loadVideoFile(const QString &path);
    void showWorkspace();
    void showPage(QWidget *page);
    void updateNavActive();
    void onRightToolbarPage(int page);
    void onStyleCardChanged(const SubtitleStyle &s);
    void onSubtitlePositionEdited();
    void onGlossaryCardChanged();
    void onPromptCardChanged();
    void refreshTranscriptionAvailability();
    void updateWorkspaceActions();
    void updateCountLabel();

    SubtitleModel *m_model = nullptr;
    TranscriptionEngine *m_transcriber = nullptr;
    TranslationEngine *m_translator = nullptr;
    SubtitleCorrectionEngine *m_corrector = nullptr;
    AppUpdateChecker *m_appUpdate = nullptr;
    AppUpdateInstaller *m_appUpdater = nullptr;
    AppReleaseInfo m_availableRelease;
    QPointer<UpdateDialog> m_updateDialog;
    FFmpegExporter *m_exporter = nullptr;
    QString m_currentVideoPath;
    qint64 m_videoDurationMs = 0;

    VideoPreview *m_videoPreview = nullptr;
    WaveformWidget *m_waveform = nullptr;
    SubtitleEditor *m_editor = nullptr;
    SubtitleStyleCard *m_styleCard = nullptr;
    GlossaryCard *m_glossCard = nullptr;
    PromptCard *m_promptCard = nullptr;
    QStackedWidget *m_rightStack = nullptr;
    QSplitter *m_topSplit = nullptr;
    QPushButton *m_rightTranscriptBtn = nullptr;
    QPushButton *m_rightStyleBtn = nullptr;
    QPushButton *m_rightGlossBtn = nullptr;
    QPushButton *m_rightPromptBtn = nullptr;

    QLabel *m_titleLabel = nullptr;
    QLabel *m_fileNameLabel = nullptr;
    QFrame *m_statusDot = nullptr;
    QLabel *m_emptyIcon = nullptr;
    QLabel *m_readyText = nullptr;
    QLabel *m_sidebarEdition = nullptr;
    QLabel *m_sidebarHint = nullptr;
    QPushButton *m_navWorkspaceButton = nullptr;
    QPushButton *m_navModelsButton = nullptr;
    QPushButton *m_navSettingsButton = nullptr;
    QPushButton *m_updatePillBtn = nullptr;

    QPushButton *m_fileOpenBtn = nullptr;
    QPushButton *m_fileTranscribeBtn = nullptr;
    QPushButton *m_fileTranslateBtn = nullptr;
    QPushButton *m_fileExportBtn = nullptr;
    QPushButton *m_stopTranscribeButton = nullptr;
    QToolButton *m_moreToolsBtn = nullptr;
    QMenu *m_moreToolsMenu = nullptr;
    QAction *m_importAction = nullptr;
    QAction *m_smartSplitAction = nullptr;
    QAction *m_cutAlignAction = nullptr;
    QFrame *m_workspaceEmpty = nullptr;
    QPushButton *m_emptyOpenBtn = nullptr;
    QLabel *m_countLabel = nullptr;

    QProgressBar *m_progressBar = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_languageLabel = nullptr;
    QLabel *m_safeFrameLabel = nullptr;
    QLabel *m_previewLabel = nullptr;
    QLabel *m_timelineLabel = nullptr;
    QComboBox *m_languageCombo = nullptr;
    QComboBox *m_safeFrameCombo = nullptr;
    QLabel *m_decodeLabel = nullptr;
    QComboBox *m_decodeCombo = nullptr;

    QStackedWidget *m_pages = nullptr;
    QWidget *m_workspacePage = nullptr;
    ModelManagerPage *m_modelsPage = nullptr;
    SettingsDialog *m_settingsPage = nullptr;
    LocalModelManager *m_updateManager = nullptr;
    QList<GlossaryEntry> m_activeGlossary;
    int m_activeTasks = 0;
#ifdef Q_OS_MACOS
    uint32_t m_sleepAssertionId = 0;
#endif
};
