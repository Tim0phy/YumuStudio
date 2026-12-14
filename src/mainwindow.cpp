#pragma warning(disable: 4996)
#include "mainwindow.h"

#include "appconfig.h"
#include "appupdatechecker.h"
#include "appupdateinstaller.h"
#include "backendcatalog.h"
#include "updatedialog.h"
#include "exportdialog.h"
#include "glossary.h"
#include "glossarycard.h"
#include "learnedterms.h"
#include "localmodelmanager.h"
#include "modelcatalog.h"
#include "modelmanagerpage.h"
#include "promptcard.h"
#include "settingsdialog.h"
#include "simpleexportdialog.h"
#include "stackanimator.h"
#include "subtitlecorrectionengine.h"
#include "subtitleeditor.h"
#include "subtitlerefiner.h"
#include "subtitlestylecard.h"
#include "subtitletools.h"
#include "timefmt.h"
#include "translationpreviewdialog.h"
#include "typography.h"
#include "uiicon.h"
#include "uitheme.h"
#include "videopreview.h"
#include "waveformwidget.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyle>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#endif

namespace {
QLabel *secondaryLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName("secondaryText");
    return label;
}

QString modelVariant(const QString &modelId)
{
    return modelId.section(QLatin1Char(':'), 0, 0);
}
} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    setWindowTitle(tr("Yumu Studio"));
    setWindowIcon(QIcon(":/app.ico"));
    setMinimumSize(1080, 720);
    resize(1440, 900);
    setAcceptDrops(true);

    AppConfig::instance().load();
    m_model = new SubtitleModel(this);
    m_transcriber = new TranscriptionEngine(this);
    m_translator = new TranslationEngine(this);
    m_corrector = new SubtitleCorrectionEngine(this);
    m_appUpdate = new AppUpdateChecker(this);
    m_appUpdater = new AppUpdateInstaller(this);
    m_exporter = new FFmpegExporter(this);

    buildUI();
    connectSignals();
    if (qApp) qApp->installEventFilter(this);
    refreshLanguageChoices();
    refreshTranscriptionAvailability();

    const auto promoted = LearnedTerms::autoPromote(AppConfig::instance().system.mistakeThreshold);
    if (!promoted.isEmpty())
        updateStatusBar(tr("Auto-added %1 learned term(s) to glossary").arg(promoted.size()));

    if (AppConfig::instance().update.enabled) {
        QTimer::singleShot(2000, this, [this] {
            const auto &cfg = AppConfig::instance().update;
            m_appUpdate->check(cfg.repoOwner, cfg.repoName);
        });
    }
    QTimer::singleShot(600, this, &MainWindow::ensureRuntimeBackend);
}

MainWindow::~MainWindow()
{
#ifdef Q_OS_MACOS
    if (m_sleepAssertionId != 0) {
        IOPMAssertionRelease(m_sleepAssertionId);
        m_sleepAssertionId = 0;
    }
#endif
    if (qApp) qApp->removeEventFilter(this);
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event)
{
    if (event->type() == QEvent::KeyPress && isActiveWindow()
        && m_videoPreview && m_videoPreview->isVisible()) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Space && ke->modifiers() == Qt::NoModifier && !ke->isAutoRepeat()) {
            QWidget *fw = QApplication::focusWidget();
            const bool typing = fw && (qobject_cast<QLineEdit *>(fw)
                                       || qobject_cast<QTextEdit *>(fw)
                                       || qobject_cast<QPlainTextEdit *>(fw)
                                       || qobject_cast<QAbstractSpinBox *>(fw)
                                       || qobject_cast<QComboBox *>(fw)
                                       || qobject_cast<QAbstractButton *>(fw));
            if (!typing) {
                m_videoPreview->togglePlayPause();
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(obj, event);
}

QWidget *MainWindow::buildSidebar()
{
    auto *sidebar = new QFrame(this);
    sidebar->setObjectName("sidebar");
    sidebar->setFixedWidth(216);
    auto *layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(18, 26, 18, 20);
    layout->setSpacing(8);

    auto *brand = new QLabel(QStringLiteral("Yumu"), sidebar);
    brand->setObjectName("brandTitle");
    Typography::setTracking(brand, -0.5);
    auto *edition = new QLabel(tr("Subtitle Studio"), sidebar);
    edition->setObjectName("brandSubtitle");
    Typography::setTracking(edition, 0.6);
    m_sidebarEdition = edition;
    layout->addWidget(brand);
    layout->addWidget(edition);
    layout->addSpacing(26);

    const int iconSize = 18;
    auto makeNav = [&](const QString &text, UiIcon::Glyph glyph) {
        auto *button = new QPushButton(text, sidebar);
        button->setObjectName("navButton");
        button->setCheckable(true);
        button->setAutoExclusive(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumHeight(38);
        button->setIconSize(QSize(iconSize, iconSize));
        button->setIcon(UiIcon::glyph(glyph, UiTheme::textSecond()));
        layout->addWidget(button);
        return button;
    };
    m_navWorkspaceButton = makeNav(tr("Workspace"), UiIcon::Glyph::House);
    m_navModelsButton = makeNav(tr("Models"), UiIcon::Glyph::Cpu);
    m_navSettingsButton = makeNav(tr("Settings"), UiIcon::Glyph::Gear);
    m_navWorkspaceButton->setAccessibleName(tr("Workspace"));
    m_navModelsButton->setAccessibleName(tr("Models"));
    m_navSettingsButton->setAccessibleName(tr("Settings"));
    connect(m_navWorkspaceButton, &QPushButton::clicked, this, &MainWindow::showWorkspace);
    connect(m_navModelsButton, &QPushButton::clicked, this, &MainWindow::openModels);
    connect(m_navSettingsButton, &QPushButton::clicked, this, &MainWindow::openSettings);
    m_navWorkspaceButton->setChecked(true);

    layout->addStretch();
    m_updatePillBtn = new QPushButton(sidebar);
    m_updatePillBtn->setObjectName(QStringLiteral("updatePillButton"));
    m_updatePillBtn->setCursor(Qt::PointingHandCursor);
    m_updatePillBtn->hide();
    connect(m_updatePillBtn, &QPushButton::clicked, this, &MainWindow::showUpdateDialog);
    layout->addWidget(m_updatePillBtn);

    auto *hint = secondaryLabel(tr("Local transcription.\nYour media stays on this computer."), sidebar);
    hint->setWordWrap(true);
    m_sidebarHint = hint;
    layout->addWidget(hint);
    auto *version = new QLabel(QStringLiteral("v%1").arg(QStringLiteral(APP_VERSION)), sidebar);
    version->setObjectName("brandSubtitle");
    layout->addWidget(version);
    return sidebar;
}

QWidget *MainWindow::buildTopBar()
{
    auto *bar = new QFrame(this);
    bar->setObjectName("topBar");
    bar->setFixedHeight(72);
    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(24, 10, 24, 10);
    layout->setSpacing(14);

    auto *titles = new QVBoxLayout;
    titles->setSpacing(1);
    m_titleLabel = new QLabel(tr("Workspace"), bar);
    m_titleLabel->setObjectName("pageTitleSmall");
    Typography::setTracking(m_titleLabel, -0.2);
    m_fileNameLabel = secondaryLabel(tr("Open a video to begin"), bar);
    titles->addWidget(m_titleLabel);
    titles->addWidget(m_fileNameLabel);
    layout->addLayout(titles);
    layout->addStretch();

    auto *pill = new QFrame(bar);
    pill->setObjectName("statusPillFrame");
    auto *pillLayout = new QHBoxLayout(pill);
    pillLayout->setContentsMargins(12, 6, 12, 6);
    auto *dot = new QFrame(pill);
    dot->setObjectName("statusDot");
    dot->setFixedSize(8, 8);
    dot->setProperty("state", "ready");
    m_statusDot = dot;
    m_readyText = new QLabel(tr("Ready"), pill);
    pillLayout->addWidget(dot);
    pillLayout->addWidget(m_readyText);
    layout->addWidget(pill);
    return bar;
}

QWidget *MainWindow::buildWorkspace()
{
    auto *page = new QWidget(this);
    page->setObjectName("workspace");
    auto *root = new QVBoxLayout(page);
    root->setContentsMargins(20, 16, 20, 20);
    root->setSpacing(14);

    auto *commands = new QFrame(page);
    commands->setObjectName("commandBar");
    auto *commandLayout = new QHBoxLayout(commands);
    commandLayout->setContentsMargins(8, 7, 8, 7);
    commandLayout->setSpacing(6);
    auto makeCommand = [&](const QString &text, const QString &objectName, UiIcon::Glyph glyph, const QColor &iconColor) {
        auto *button = new QPushButton(text, commands);
        button->setObjectName(objectName);
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumHeight(34);
        button->setIconSize(QSize(16, 16));
        button->setIcon(UiIcon::glyph(glyph, iconColor));
        commandLayout->addWidget(button);
        return button;
    };
    m_fileOpenBtn = makeCommand(tr("Open"), "secondaryButton", UiIcon::Glyph::Folder, UiTheme::text());
    m_fileTranscribeBtn = makeCommand(tr("Transcribe"), "primaryButton", UiIcon::Glyph::Waveform, QColor(Qt::white));
    m_stopTranscribeButton = makeCommand(tr("Stop"), "dangerButton", UiIcon::Glyph::Stop, QColor(Qt::white));
    m_stopTranscribeButton->hide();
    commandLayout->addStretch();
    m_fileTranslateBtn = makeCommand(tr("Translate"), "quietButton", UiIcon::Glyph::Globe, UiTheme::textSecond());
    m_fileExportBtn = makeCommand(tr("Export"), "quietButton", UiIcon::Glyph::TrayUp, UiTheme::textSecond());
    m_moreToolsBtn = new QToolButton(commands);
    m_moreToolsBtn->setObjectName("quietToolButton");
    m_moreToolsBtn->setText(tr("More…"));
    m_moreToolsBtn->setCursor(Qt::PointingHandCursor);
    m_moreToolsBtn->setPopupMode(QToolButton::InstantPopup);
    m_moreToolsBtn->setMinimumHeight(34);
    m_moreToolsMenu = new QMenu(m_moreToolsBtn);
    m_importAction = m_moreToolsMenu->addAction(tr("Import SRT"));
    m_smartSplitAction = m_moreToolsMenu->addAction(tr("Smart split"));
    m_smartSplitAction->setToolTip(tr("Re-split subtitles to fit reading speed: characters per line, lines per cue and maximum on-screen time"));
    m_cutAlignAction = m_moreToolsMenu->addAction(tr("Cut align"));
    m_cutAlignAction->setToolTip(tr("Detect scene cuts in the video and snap subtitle boundaries to them"));
    m_moreToolsBtn->setMenu(m_moreToolsMenu);
    commandLayout->addWidget(m_moreToolsBtn);
    root->addWidget(commands);

    auto *topSplit = new QSplitter(Qt::Horizontal, page);
    topSplit->setObjectName("topSplit");
    topSplit->setHandleWidth(14);
    topSplit->setChildrenCollapsible(false);
    m_topSplit = topSplit;

    auto *previewCard = new QFrame(topSplit);
    previewCard->setObjectName("surfaceCard");
    auto *previewLayout = new QVBoxLayout(previewCard);
    previewLayout->setContentsMargins(16, 14, 16, 14);
    previewLayout->setSpacing(10);

    auto *previewHead = new QHBoxLayout;
    m_previewLabel = new QLabel(tr("Preview"), previewCard);
    m_previewLabel->setObjectName("cardTitle");
    previewHead->addWidget(m_previewLabel);
    previewHead->addStretch();
    m_safeFrameLabel = new QLabel(tr("Safe area"), previewCard);
    previewHead->addWidget(m_safeFrameLabel);
    m_safeFrameCombo = new QComboBox(previewCard);
    m_safeFrameCombo->addItem(tr("Off"), int(VideoPreview::SafeFrameNone));
    m_safeFrameCombo->addItem(tr("General safe area"), int(VideoPreview::SafeFrameGeneral));
    m_safeFrameCombo->addItem(QStringLiteral("YouTube"), int(VideoPreview::SafeFrameYouTube));
    m_safeFrameCombo->addItem(QStringLiteral("Shorts"), int(VideoPreview::SafeFrameYouTubeShorts));
    m_safeFrameCombo->addItem(QStringLiteral("Facebook"), int(VideoPreview::SafeFrameFacebook));
    m_safeFrameCombo->addItem(QStringLiteral("Reels"), int(VideoPreview::SafeFrameReels));
    m_safeFrameCombo->addItem(QStringLiteral("TikTok"), int(VideoPreview::SafeFrameTikTok));
    m_safeFrameCombo->addItem(QStringLiteral("IG Story"), int(VideoPreview::SafeFrameIGStory));
    previewHead->addWidget(m_safeFrameCombo);
    previewLayout->addLayout(previewHead);

    auto *perf = new QHBoxLayout;
    perf->setSpacing(8);
    m_decodeLabel = new QLabel(tr("Decode"), previewCard);
    perf->addWidget(m_decodeLabel);
    m_decodeCombo = new QComboBox(previewCard);
    m_decodeCombo->addItem(tr("CPU"), false);
    m_decodeCombo->addItem(tr("GPU"), true);
    m_decodeCombo->setCurrentIndex(AppConfig::instance().preview.hardwarePreview ? 1 : 0);
    m_decodeCombo->setToolTip(tr("Choose whether the CPU or the GPU decodes the preview video"));
    perf->addWidget(m_decodeCombo);
    perf->addStretch();
    m_languageLabel = new QLabel(tr("Language"), previewCard);
    perf->addWidget(m_languageLabel);
    m_languageCombo = new QComboBox(previewCard);
    m_languageCombo->setMinimumWidth(230);
    m_languageCombo->setMaxVisibleItems(12);
    perf->addWidget(m_languageCombo);
    previewLayout->addLayout(perf);

    m_videoPreview = new VideoPreview(previewCard);
    m_videoPreview->setMinimumSize(420, 250);
    m_videoPreview->setModel(m_model);
    m_videoPreview->setSubtitleStyle(m_model->style());
    m_videoPreview->setHardwarePreview(AppConfig::instance().preview.hardwarePreview);
    previewLayout->addWidget(m_videoPreview, 1);

    m_workspaceEmpty = new QFrame(previewCard);
    m_workspaceEmpty->setObjectName("emptyWorkspace");
    auto *emptyLayout = new QVBoxLayout(m_workspaceEmpty);
    emptyLayout->setContentsMargins(36, 28, 36, 28);
    emptyLayout->setSpacing(10);
    emptyLayout->addStretch();
    m_emptyIcon = new QLabel(m_workspaceEmpty);
    m_emptyIcon->setAlignment(Qt::AlignCenter);
    m_emptyIcon->setPixmap(UiIcon::glyph(UiIcon::Glyph::Waveform, UiTheme::accent()).pixmap(52, 52));
    emptyLayout->addWidget(m_emptyIcon, 0, Qt::AlignHCenter);
    auto *emptyTitle = new QLabel(tr("Bring in a video"), m_workspaceEmpty);
    emptyTitle->setObjectName("emptyTitle");
    emptyTitle->setAlignment(Qt::AlignCenter);
    Typography::setTracking(emptyTitle, -0.3);
    emptyLayout->addWidget(emptyTitle);
    auto *emptySubtitle = new QLabel(
        tr("Drop a video anywhere in this window, or choose a file to begin."),
        m_workspaceEmpty);
    emptySubtitle->setObjectName("emptySubtitleText");
    emptySubtitle->setAlignment(Qt::AlignCenter);
    emptySubtitle->setWordWrap(true);
    emptyLayout->addWidget(emptySubtitle);
    emptyLayout->addSpacing(8);
    m_emptyOpenBtn = new QPushButton(tr("Choose video…"), m_workspaceEmpty);
    m_emptyOpenBtn->setObjectName("primaryButton");
    m_emptyOpenBtn->setCursor(Qt::PointingHandCursor);
    m_emptyOpenBtn->setMinimumHeight(38);
    m_emptyOpenBtn->setAccessibleName(tr("Choose video"));
    emptyLayout->addWidget(m_emptyOpenBtn, 0, Qt::AlignHCenter);
    auto *emptyHint = new QLabel(tr("Your media and subtitles stay on this computer."), m_workspaceEmpty);
    emptyHint->setObjectName("emptyHint");
    emptyHint->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyHint);
    emptyLayout->addStretch();
    previewLayout->addWidget(m_workspaceEmpty, 1);
    m_videoPreview->hide();
    topSplit->addWidget(previewCard);

    auto *right = new QWidget(topSplit);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(10);

    auto *segments = new QFrame(right);
    segments->setObjectName("segmentedBar");
    auto *segmentLayout = new QHBoxLayout(segments);
    segmentLayout->setContentsMargins(4, 4, 4, 4);
    segmentLayout->setSpacing(2);
    auto makeSegment = [&](const QString &text) {
        auto *button = new QPushButton(text, segments);
        button->setObjectName("segmentedButton");
        button->setCheckable(true);
        button->setAutoExclusive(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumHeight(32);
        segmentLayout->addWidget(button);
        return button;
    };
    m_rightTranscriptBtn = makeSegment(tr("Subtitles"));
    m_rightStyleBtn = makeSegment(tr("Style"));
    m_rightGlossBtn = makeSegment(tr("Glossary"));
    m_rightPromptBtn = makeSegment(tr("Prompt"));
    m_rightTranscriptBtn->setChecked(true);
    segmentLayout->addStretch();
    m_countLabel = new QLabel(tr("0 subtitles"), segments);
    m_countLabel->setObjectName("secondaryText");
    m_countLabel->setContentsMargins(6, 0, 6, 0);
    segmentLayout->addWidget(m_countLabel);
    connect(m_rightTranscriptBtn, &QPushButton::clicked, this, [this] { onRightToolbarPage(0); });
    connect(m_rightStyleBtn, &QPushButton::clicked, this, [this] { onRightToolbarPage(1); });
    connect(m_rightGlossBtn, &QPushButton::clicked, this, [this] { onRightToolbarPage(2); });
    connect(m_rightPromptBtn, &QPushButton::clicked, this, [this] { onRightToolbarPage(3); });
    rightLayout->addWidget(segments);

    auto *rightCard = new QFrame(right);
    rightCard->setObjectName("surfaceCard");
    auto *rightCardLayout = new QVBoxLayout(rightCard);
    rightCardLayout->setContentsMargins(12, 10, 12, 10);
    rightCardLayout->setSpacing(0);
    m_rightStack = new QStackedWidget(rightCard);
    m_editor = new SubtitleEditor(m_rightStack);
    m_editor->setModel(m_model);
    m_styleCard = new SubtitleStyleCard(m_rightStack);
    m_styleCard->setStyle(m_model->style());
    connect(m_styleCard, &SubtitleStyleCard::styleChanged, this, &MainWindow::onStyleCardChanged);
    m_glossCard = new GlossaryCard(m_rightStack);
    connect(m_glossCard, &GlossaryCard::glossaryChanged, this, &MainWindow::onGlossaryCardChanged);
    m_promptCard = new PromptCard(m_rightStack);
    connect(m_promptCard, &PromptCard::promptChanged, this, &MainWindow::onPromptCardChanged);
    m_rightStack->addWidget(m_editor);
    m_rightStack->addWidget(m_styleCard);
    m_rightStack->addWidget(m_glossCard);
    m_rightStack->addWidget(m_promptCard);
    rightCardLayout->addWidget(m_rightStack, 1);
    rightLayout->addWidget(rightCard, 1);
    topSplit->addWidget(right);
    topSplit->setStretchFactor(0, 3);
    topSplit->setStretchFactor(1, 2);
    const QList<int> saved = AppConfig::instance().workspace.topSplitSizes;
    topSplit->setSizes(saved.size() == 2 && saved.at(0) > 100 ? saved : QList<int>{880, 580});
    connect(topSplit, &QSplitter::splitterMoved, this, [this] {
        AppConfig::instance().workspace.topSplitSizes = m_topSplit->sizes();
        AppConfig::instance().save();
    });
    root->addWidget(topSplit, 1);

    auto *timeline = new QFrame(page);
    timeline->setObjectName("surfaceCard");
    auto *timelineLayout = new QVBoxLayout(timeline);
    timelineLayout->setContentsMargins(16, 10, 16, 12);
    timelineLayout->setSpacing(6);
    m_timelineLabel = new QLabel(tr("Timeline"), timeline);
    m_timelineLabel->setObjectName("cardTitle");
    timelineLayout->addWidget(m_timelineLabel);
    m_waveform = new WaveformWidget(timeline);
    m_waveform->setModel(m_model);
    m_waveform->setMinimumHeight(120);
    m_waveform->setMaximumHeight(180);
    timelineLayout->addWidget(m_waveform);
    root->addWidget(timeline);
    return page;
}

void MainWindow::buildUI()
{
    m_progressBar = new QProgressBar;
    m_progressBar->setFixedWidth(150);
    m_progressBar->setFixedHeight(6);
    m_progressBar->setTextVisible(false);
    m_progressBar->hide();
    m_statusLabel = new QLabel(tr("Ready"));
    statusBar()->addPermanentWidget(m_statusLabel);
    statusBar()->addPermanentWidget(m_progressBar);
    statusBar()->setSizeGripEnabled(true);

    m_pages = new QStackedWidget(this);
    m_pages->setObjectName("pages");
    m_workspacePage = buildWorkspace();
    m_pages->addWidget(m_workspacePage);
    m_pages->setCurrentIndex(0);

    auto *shell = new QWidget(this);
    shell->setObjectName("yumuShell");
    auto *shellLayout = new QHBoxLayout(shell);
    shellLayout->setContentsMargins(0, 0, 0, 0);
    shellLayout->setSpacing(0);
    shellLayout->addWidget(buildSidebar());

    auto *main = new QWidget(shell);
    auto *mainLayout = new QVBoxLayout(main);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);
    mainLayout->addWidget(buildTopBar());
    mainLayout->addWidget(m_pages, 1);
    shellLayout->addWidget(main, 1);
    setCentralWidget(shell);
    connect(m_navWorkspaceButton, &QPushButton::toggled, this, [this] { refreshChromeIcons(); });
    connect(m_navModelsButton, &QPushButton::toggled, this, [this] { refreshChromeIcons(); });
    connect(m_navSettingsButton, &QPushButton::toggled, this, [this] { refreshChromeIcons(); });
    refreshChromeIcons();
    updateNavActive();
}

void MainWindow::createSettingsPage()
{
    SettingsDialog *page = new SettingsDialog(m_pages);
    page->setWindowFlags(Qt::Widget);
    page->setObjectName("settingsPage");
    connect(page, &SettingsDialog::appearanceChanged, this, [this] {
        if (m_videoPreview) m_videoPreview->onThemeChanged();
        if (m_waveform) m_waveform->onThemeChanged();
        refreshChromeIcons();
    });
    connect(page, &QDialog::accepted, this, [this] {
        updateStatusBar(tr("Settings saved"));
    });
    connect(page, &QDialog::rejected, this, [this] {
        updateStatusBar(tr("Changes discarded"));
    });
    connect(page, &SettingsDialog::languageChanged, this, [this] {
        retranslateUi();
        if (m_settingsPage) {
            const bool wasOnSettings = (m_pages->currentWidget() == m_settingsPage);
            const int subPage = m_settingsPage->currentPage();
            m_pages->removeWidget(m_settingsPage);
            m_settingsPage->deleteLater();
            m_settingsPage = nullptr;
            createSettingsPage();
            m_settingsPage->showPage(subPage);
            if (wasOnSettings) {
                m_pages->setCurrentWidget(m_settingsPage);
                updateNavActive();
            }
        }
    });
    connect(page, &SettingsDialog::previewConfigChanged, this, [this] {
        const auto &cfg = AppConfig::instance().preview;
        if (m_decodeCombo) {
            const QSignalBlocker blocker(m_decodeCombo);
            m_decodeCombo->setCurrentIndex(cfg.hardwarePreview ? 1 : 0);
        }
        if (m_videoPreview) {
            m_videoPreview->setHardwarePreview(cfg.hardwarePreview);
        }
    });
    connect(page, &SettingsDialog::checkForUpdatesRequested,
            this, &MainWindow::checkForUpdatesManually);
    m_settingsPage = page;
    m_pages->addWidget(page);
}

void MainWindow::connectSignals()
{
    connect(m_transcriber, &TranscriptionEngine::progressChanged,
            this, &MainWindow::onTranscriptionProgress);
    connect(m_transcriber, &TranscriptionEngine::entriesReady,
            this, &MainWindow::onEntriesReady);
    connect(m_transcriber, &TranscriptionEngine::finished,
            this, &MainWindow::onTranscriptionFinished);
    connect(m_transcriber, &TranscriptionEngine::warning, this, [this](const QString &message) {
        updateStatusBar(message);
    });

    connect(m_translator, &TranslationEngine::progressChanged,
            this, [this](int pct, const QString &message) { setProgress(pct, message); });
    connect(m_translator, &TranslationEngine::batchTranslated,
            this, &MainWindow::onTranslationBatch);
    connect(m_translator, &TranslationEngine::finished, this, [this](bool ok, const QString &error) {
        endTask();
        if (!ok) QMessageBox::warning(this, tr("Translation failed"), error);
        else updateStatusBar(tr("Translation complete"));
    });
    connect(m_corrector, &SubtitleCorrectionEngine::progressChanged,
            this, [this](int pct, const QString &message) { setProgress(pct, message); });
    connect(m_corrector, &SubtitleCorrectionEngine::entryCorrected,
            this, &MainWindow::onSubtitleCorrected);
    connect(m_corrector, &SubtitleCorrectionEngine::finished,
            this, &MainWindow::onCorrectionFinished);
    connect(m_editor, &SubtitleEditor::correctionRequested,
            this, &MainWindow::startSubtitleCorrection);
    connect(m_appUpdate, &AppUpdateChecker::checkFinished,
            this, &MainWindow::onAppUpdateCheckFinished);
    connect(m_appUpdater, &AppUpdateInstaller::progressChanged, this, [this](int pct, const QString &status) {
        if (m_updateDialog) m_updateDialog->setProgress(pct, status);
    });
    connect(m_appUpdater, &AppUpdateInstaller::finished, this, [this](bool ok, bool readyToRestart, const QString &error) {
        if (m_updateDialog) {
            if (!ok) m_updateDialog->showError(error);
            else if (readyToRestart) m_updateDialog->accept();
        } else if (!ok && !error.isEmpty()) {
            updateStatusBar(error.left(80));
        }
        updateWorkspaceActions();
        if (ok && readyToRestart) qApp->quit();
    });
    connect(m_exporter, &FFmpegExporter::progressChanged,
            this, [this](int pct, const QString &message) { setProgress(pct, message); });
    connect(m_exporter, &FFmpegExporter::finished,
            this, &MainWindow::onExportFinished);

    connect(m_videoPreview, &VideoPreview::positionChanged, m_waveform,
            &WaveformWidget::setPositionMs, Qt::QueuedConnection);
    connect(m_videoPreview, &VideoPreview::positionChanged, m_editor,
            &SubtitleEditor::highlightAtMs, Qt::QueuedConnection);
    connect(m_videoPreview, &VideoPreview::durationChanged, m_waveform,
            &WaveformWidget::setDurationMs);
    connect(m_videoPreview, &VideoPreview::durationChanged, this, [this](qint64 durationMs) {
        m_videoDurationMs = durationMs;
        if (!m_currentVideoPath.isEmpty()) m_waveform->setMediaFile(m_currentVideoPath);
    });
    connect(m_waveform, &WaveformWidget::seekRequested, m_videoPreview, &VideoPreview::seekTo);
    connect(m_waveform, &WaveformWidget::scrubStarted, m_videoPreview, &VideoPreview::beginScrub);
    connect(m_waveform, &WaveformWidget::scrubMoved, m_videoPreview, &VideoPreview::scrubTo);
    connect(m_waveform, &WaveformWidget::scrubEnded, m_videoPreview, &VideoPreview::endScrub);
    connect(m_editor, &SubtitleEditor::jumpRequested, m_videoPreview, &VideoPreview::seekTo);
    connect(m_editor, &SubtitleEditor::selectionChanged, m_videoPreview, &VideoPreview::setSelectedRow);
    connect(m_waveform, &WaveformWidget::selectionChanged, m_videoPreview, &VideoPreview::setSelectedRow);

    connect(m_editor, &SubtitleEditor::splitRequested, this,
            [this](int row, qint64 ms) { m_model->splitAt(row, ms); });
    connect(m_editor, &SubtitleEditor::mergeRequested, this,
            [this](int r1, int r2) { m_model->mergeRows(r1, r2); });
    connect(m_editor, qOverload<int>(&SubtitleEditor::deleteRequested), this,
            [this](int row) { m_model->removeEntry(row); });
    connect(m_editor, qOverload<const QList<int> &>(&SubtitleEditor::deleteRequested), this,
            [this](const QList<int> &rows) { m_model->removeEntries(rows); });
    connect(m_waveform, &WaveformWidget::subtitleMoved, this,
            [this] { updateStatusBar(tr("Subtitle timing updated")); });
    connect(m_waveform, &WaveformWidget::selectionChanged, this, [this](int row) {
        if (row < 0) updateStatusBar(tr("Ready"));
        else {
            const auto &entry = m_model->entryAt(row);
            updateStatusBar(tr("Subtitle %1: %2 → %3")
                .arg(row + 1)
                .arg(TimeFmt::formatClock(entry.startMs, true),
                     TimeFmt::formatClock(entry.endMs, true)));
        }
    });

    auto *undo = new QShortcut(QKeySequence::Undo, this);
    auto *redo = new QShortcut(QKeySequence::Redo, this);
    connect(undo, &QShortcut::activated, m_model, &SubtitleModel::undo);
    connect(redo, &QShortcut::activated, m_model, &SubtitleModel::redo);
    auto addShortcut = [this](const QKeySequence &key, auto slot) {
        auto *shortcut = new QShortcut(key, this);
        connect(shortcut, &QShortcut::activated, this, slot);
    };
    addShortcut(QKeySequence::Open, &MainWindow::openVideo);
    addShortcut(QKeySequence(QStringLiteral("Ctrl+S")), &MainWindow::exportSRT);
    addShortcut(QKeySequence(QStringLiteral("Ctrl+G")), &MainWindow::startTranscription);
    addShortcut(QKeySequence(QStringLiteral("Ctrl+T")), &MainWindow::startTranslation);
    addShortcut(QKeySequence(QStringLiteral("Ctrl+E")), &MainWindow::startExport);
    addShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+E")), &MainWindow::startAdvancedExport);
    addShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+T")), &MainWindow::showTranslationPreview);

    connect(m_fileOpenBtn, &QPushButton::clicked, this, &MainWindow::openVideo);
    connect(m_emptyOpenBtn, &QPushButton::clicked, this, &MainWindow::openVideo);
    connect(m_fileTranscribeBtn, &QPushButton::clicked, this, &MainWindow::startTranscription);
    connect(m_fileTranslateBtn, &QPushButton::clicked, this, &MainWindow::startTranslation);
    connect(m_fileExportBtn, &QPushButton::clicked, this, &MainWindow::startExport);
    connect(m_stopTranscribeButton, &QPushButton::clicked, this, &MainWindow::stopTranscription);
    connect(m_importAction, &QAction::triggered, this, &MainWindow::importSRT);
    connect(m_smartSplitAction, &QAction::triggered, this, &MainWindow::openSmartSplit);
    connect(m_cutAlignAction, &QAction::triggered, this, &MainWindow::openCutAlign);

    connect(m_languageCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index < 0) return;
        AppConfig::instance().transcription.language = m_languageCombo->itemData(index).toString();
        AppConfig::instance().save();
    });
    connect(m_safeFrameCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index >= 0) m_videoPreview->setSafeFrame(m_safeFrameCombo->itemData(index).toInt());
    });
    connect(m_decodeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index < 0) return;
        m_videoPreview->setHardwarePreview(m_decodeCombo->itemData(index).toBool());
    });
    connect(m_videoPreview, &VideoPreview::subtitlePositionEdited,
            this, &MainWindow::onSubtitlePositionEdited);
    connect(m_videoPreview, &VideoPreview::hardwareDecodeFailed, this, [this](const QString &reason) {
        updateStatusBar(tr("GPU decoding failed; using CPU: %1").arg(reason.left(100)));
        if (m_decodeCombo) {
            const QSignalBlocker blocker(m_decodeCombo);
            m_decodeCombo->setCurrentIndex(0); // CPU
        }
    });
    connect(m_model, &SubtitleModel::entriesChanged, m_waveform,
            QOverload<>::of(&QWidget::update));
    connect(m_model, &SubtitleModel::entriesChanged, this, [this] {
        updateCountLabel();
        updateWorkspaceActions();
    });
    updateCountLabel();
    updateWorkspaceActions();
}

void MainWindow::refreshLanguageChoices()
{
    if (!m_languageCombo) return;
    auto &config = AppConfig::instance();
    QStringList codes;
    const CatalogModel model = ModelCatalog::find(modelVariant(config.transcription.modelId));
    if (!model.variant.isEmpty()) codes = model.languages;
    if (codes.isEmpty()) codes = {QStringLiteral("zh"), QStringLiteral("yue"), QStringLiteral("en"),
                                 QStringLiteral("ja"), QStringLiteral("ko")};
    codes.removeDuplicates();
    codes.sort();
    const QString wanted = config.transcription.language.isEmpty()
        ? QStringLiteral("auto") : config.transcription.language;
    const QSignalBlocker blocker(m_languageCombo);
    m_languageCombo->clear();
    m_languageCombo->addItem(tr("Auto detect"), QStringLiteral("auto"));
    for (const QString &code : codes) {
        m_languageCombo->addItem(ModelCatalog::languageDisplayName(code), code);
    }
    int index = m_languageCombo->findData(wanted);
    if (index < 0) {
        index = 0;
        config.transcription.language = QStringLiteral("auto");
        config.save();
    }
    m_languageCombo->setCurrentIndex(index);
}

void MainWindow::refreshChromeIcons()
{
    const QColor normal = UiTheme::textSecond();
    const auto nav = [this](QPushButton *button, UiIcon::Glyph glyph, bool checked) {
        if (button) button->setIcon(UiIcon::glyph(glyph, checked ? UiTheme::navActiveText() : UiTheme::textSecond()));
    };
    nav(m_navWorkspaceButton, UiIcon::Glyph::House, m_navWorkspaceButton && m_navWorkspaceButton->isChecked());
    nav(m_navModelsButton, UiIcon::Glyph::Cpu, m_navModelsButton && m_navModelsButton->isChecked());
    nav(m_navSettingsButton, UiIcon::Glyph::Gear, m_navSettingsButton && m_navSettingsButton->isChecked());
    if (m_fileOpenBtn) m_fileOpenBtn->setIcon(UiIcon::glyph(UiIcon::Glyph::Folder, UiTheme::text()));
    if (m_fileTranscribeBtn) m_fileTranscribeBtn->setIcon(UiIcon::glyph(UiIcon::Glyph::Waveform, QColor(Qt::white)));
    if (m_stopTranscribeButton) m_stopTranscribeButton->setIcon(UiIcon::glyph(UiIcon::Glyph::Stop, QColor(Qt::white)));
    if (m_fileTranslateBtn) m_fileTranslateBtn->setIcon(UiIcon::glyph(UiIcon::Glyph::Globe, normal));
    if (m_fileExportBtn) m_fileExportBtn->setIcon(UiIcon::glyph(UiIcon::Glyph::TrayUp, normal));
    if (m_emptyIcon) m_emptyIcon->setPixmap(UiIcon::glyph(UiIcon::Glyph::Waveform, UiTheme::accent()).pixmap(52, 52));
}

void MainWindow::updateNavActive()
{
    if (!m_pages) return;
    QWidget *current = m_pages->currentWidget();
    if (m_navWorkspaceButton) m_navWorkspaceButton->setChecked(current == m_workspacePage);
    if (m_navModelsButton) m_navModelsButton->setChecked(current && current == m_modelsPage);
    if (m_navSettingsButton) m_navSettingsButton->setChecked(current && current == m_settingsPage);
    if (m_titleLabel) {
        if (current == m_modelsPage) m_titleLabel->setText(tr("Models"));
        else if (current == m_settingsPage) m_titleLabel->setText(tr("Settings"));
        else m_titleLabel->setText(tr("Workspace"));
    }
}

void MainWindow::showPage(QWidget *page)
{
    if (!m_pages || !page) return;
    const int index = m_pages->indexOf(page);
    if (index < 0) return;
    if (!StackAnimator::fadeIn(m_pages, index, 140)) m_pages->setCurrentIndex(index);
    updateNavActive();
}

void MainWindow::retranslateUi()
{
    setWindowTitle(m_currentVideoPath.isEmpty()
        ? tr("Yumu Studio")
        : tr("Yumu Studio — ") + QFileInfo(m_currentVideoPath).fileName());
    if (m_navWorkspaceButton) m_navWorkspaceButton->setText(tr("Workspace"));
    if (m_navModelsButton) m_navModelsButton->setText(tr("Models"));
    if (m_navSettingsButton) m_navSettingsButton->setText(tr("Settings"));
    if (m_sidebarEdition) m_sidebarEdition->setText(tr("Subtitle Studio"));
    if (m_sidebarHint) m_sidebarHint->setText(tr("Local transcription.\nYour media stays on this computer."));
    if (m_updatePillBtn && m_updatePillBtn->isVisible()) {
        const QString shownLatest = m_availableRelease.tagName.isEmpty()
            ? m_availableRelease.version
            : m_availableRelease.tagName;
        m_updatePillBtn->setText(tr("Update %1").arg(shownLatest));
        m_updatePillBtn->setToolTip(tr("Click to review and install %1").arg(shownLatest));
    }
    if (m_fileOpenBtn) m_fileOpenBtn->setText(tr("Open"));
    if (m_fileTranscribeBtn) m_fileTranscribeBtn->setText(tr("Transcribe"));
    if (m_fileTranslateBtn) m_fileTranslateBtn->setText(tr("Translate"));
    if (m_fileExportBtn) m_fileExportBtn->setText(tr("Export"));
    if (m_moreToolsBtn) m_moreToolsBtn->setText(tr("More…"));
    if (m_importAction) m_importAction->setText(tr("Import SRT"));
    if (m_smartSplitAction) {
        m_smartSplitAction->setText(tr("Smart split"));
        m_smartSplitAction->setToolTip(tr("Re-split subtitles to fit reading speed: characters per line, lines per cue and maximum on-screen time"));
    }
    if (m_cutAlignAction) {
        m_cutAlignAction->setText(tr("Cut align"));
        m_cutAlignAction->setToolTip(tr("Detect scene cuts in the video and snap subtitle boundaries to them"));
    }
    if (m_stopTranscribeButton) m_stopTranscribeButton->setText(tr("Stop"));
    if (m_emptyOpenBtn) m_emptyOpenBtn->setText(tr("Choose video…"));
    if (auto *label = findChild<QLabel *>(QStringLiteral("emptyTitle")))
        label->setText(tr("Bring in a video"));
    if (auto *label = findChild<QLabel *>(QStringLiteral("emptySubtitleText")))
        label->setText(tr("Drop a video anywhere in this window, or choose a file to begin."));
    if (auto *label = findChild<QLabel *>(QStringLiteral("emptyHint")))
        label->setText(tr("Your media and subtitles stay on this computer."));
    if (m_decodeLabel) m_decodeLabel->setText(tr("Decode"));
    if (m_decodeCombo) {
        m_decodeCombo->setItemText(0, tr("CPU"));
        m_decodeCombo->setItemText(1, tr("GPU"));
        m_decodeCombo->setToolTip(tr("Choose whether the CPU or the GPU decodes the preview video"));
    }
    if (m_languageLabel) m_languageLabel->setText(tr("Language"));
    if (m_previewLabel) m_previewLabel->setText(tr("Preview"));
    if (m_safeFrameLabel) m_safeFrameLabel->setText(tr("Safe area"));
    if (m_safeFrameCombo) {
        m_safeFrameCombo->setItemText(0, tr("Off"));
        m_safeFrameCombo->setItemText(1, tr("General safe area"));
    }
    if (m_fileNameLabel && m_currentVideoPath.isEmpty()) m_fileNameLabel->setText(tr("Open a video to begin"));
    if (m_timelineLabel) m_timelineLabel->setText(tr("Timeline"));
    if (m_rightTranscriptBtn) m_rightTranscriptBtn->setText(tr("Subtitles"));
    if (m_rightStyleBtn) m_rightStyleBtn->setText(tr("Style"));
    if (m_rightGlossBtn) m_rightGlossBtn->setText(tr("Glossary"));
    if (m_rightPromptBtn) m_rightPromptBtn->setText(tr("Prompt"));
    if (m_editor) m_editor->retranslateUi();
    if (m_styleCard) m_styleCard->retranslateUi();
    if (m_glossCard) m_glossCard->retranslateUi();
    if (m_promptCard) m_promptCard->retranslateUi();
    if (m_modelsPage) m_modelsPage->retranslateUi();
    if (m_videoPreview) m_videoPreview->retranslateUi();
    refreshLanguageChoices();
    updateNavActive();
    updateCountLabel();
    updateWorkspaceActions();
    if (!m_progressBar->isVisible()) updateStatusBar(tr("Ready"));
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        for (const QUrl &url : event->mimeData()->urls()) {
            const QString ext = QFileInfo(url.toLocalFile()).suffix().toLower();
            if (QStringList{"mp4", "mov", "mkv", "avi", "m4v", "webm"}.contains(ext)) {
                event->acceptProposedAction();
                return;
            }
        }
    }
}

void MainWindow::dropEvent(QDropEvent *event)
{
    for (const QUrl &url : event->mimeData()->urls()) {
        const QString path = url.toLocalFile();
        const QString ext = QFileInfo(path).suffix().toLower();
        if (QStringList{"mp4", "mov", "mkv", "avi", "m4v", "webm"}.contains(ext)) {
            loadVideoFile(path);
            event->acceptProposedAction();
            return;
        }
    }
}

void MainWindow::loadVideoFile(const QString &path)
{
    m_currentVideoPath = path;
    if (m_workspaceEmpty) m_workspaceEmpty->hide();
    m_videoPreview->show();
    m_videoPreview->loadMedia(path);
    setWindowTitle(tr("Yumu Studio — ") + QFileInfo(path).fileName());
    if (m_fileNameLabel) m_fileNameLabel->setText(QFileInfo(path).fileName());
    updateStatusBar(tr("Loaded: %1").arg(QFileInfo(path).fileName()));
    refreshTranscriptionAvailability();
    updateWorkspaceActions();
}

void MainWindow::openVideo()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Open video"), {},
        tr("Video files (*.mp4 *.mov *.mkv *.avi *.m4v *.webm);;All files (*.*)"));
    if (!path.isEmpty()) loadVideoFile(path);
}

void MainWindow::importSRT()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Import SRT"), {},
        tr("SRT subtitles (*.srt);;All files (*.*)"));
    if (path.isEmpty()) return;
    if (!m_model->importSRT(path))
        QMessageBox::warning(this, tr("Error"), tr("Failed to parse the SRT file."));
    else
        updateStatusBar(tr("Imported %1 subtitles").arg(m_model->rowCount()));
}

void MainWindow::exportSRT()
{
    const QString path = QFileDialog::getSaveFileName(this, tr("Export SRT"), {},
        tr("SRT subtitles (*.srt)"));
    if (path.isEmpty()) return;
    const bool ok = m_model->style().bilingualEnabled
        ? m_model->exportBilingualSRT(path) : m_model->exportSRT(path);
    if (!ok) QMessageBox::warning(this, tr("Error"), tr("Export failed."));
    else updateStatusBar(tr("SRT exported to %1").arg(path));
}

void MainWindow::refreshTranscriptionAvailability()
{
    QString variant;
    const QString cli = BackendCatalog::resolveCli(
        AppConfig::instance().transcription.computeDevice, &variant);
    const QString modelPath = AppConfig::instance().transcription.modelPath;
    const bool ready = !cli.isEmpty() && !modelPath.isEmpty() && QFileInfo::exists(modelPath);
    if (m_fileTranscribeBtn) {
        m_fileTranscribeBtn->setToolTip(ready
            ? tr("Start transcription (Ctrl+G)")
            : tr("Install the runtime and choose a model first"));
    }
    updateWorkspaceActions();
}

void MainWindow::updateWorkspaceActions()
{
    if (!m_model) return;
    const bool hasVideo = !m_currentVideoPath.isEmpty();
    const bool hasSubtitles = m_model->rowCount() > 0;
    const bool busy = hasActiveTask();
    if (m_fileTranscribeBtn) m_fileTranscribeBtn->setEnabled(hasVideo && !busy);
    if (m_fileTranslateBtn) m_fileTranslateBtn->setEnabled(hasSubtitles && !busy);
    if (m_fileExportBtn) m_fileExportBtn->setEnabled(hasSubtitles && !busy);
    if (m_smartSplitAction) m_smartSplitAction->setEnabled(hasSubtitles && !busy);
    if (m_cutAlignAction) m_cutAlignAction->setEnabled(hasVideo && !busy);
    if (m_moreToolsBtn) m_moreToolsBtn->setEnabled(!busy);
}

void MainWindow::updateCountLabel()
{
    if (!m_countLabel) return;
    m_countLabel->setText(m_model && m_model->rowCount() > 0
        ? tr("%1 subtitles").arg(m_model->rowCount())
        : tr("No subtitles"));
}

void MainWindow::startTranscription()
{
    if (m_currentVideoPath.isEmpty()) {
        QMessageBox::information(this, tr("No video"), tr("Open a video before transcribing."));
        return;
    }
    if (hasActiveTask()) return;

    auto &config = AppConfig::instance();
    QString usedVariant;
    const QString cli = BackendCatalog::resolveCli(config.transcription.computeDevice, &usedVariant);
    if (cli.isEmpty()) {
        QMessageBox::information(this, tr("Runtime required"),
            tr("Install the transcribe.cpp runtime from the Models page first."));
        openModels();
        return;
    }
    config.paths.transcribeCliPath = cli;
    config.paths.engineRoot = BackendCatalog::installRoot();
    config.save();

    const QString variant = modelVariant(config.transcription.modelId);
    const CatalogModel catalogModel = ModelCatalog::find(variant);
    const QFileInfo modelInfo(config.transcription.modelPath);
    if (config.transcription.modelPath.isEmpty() || !modelInfo.isFile()
        || modelInfo.suffix().compare(QStringLiteral("gguf"), Qt::CaseInsensitive) != 0) {
        QMessageBox::information(this, tr("Model required"),
            tr("This version uses GGUF models. Choose a compatible model on the Models page; your old model files have not been removed."));
        openModels();
        return;
    }
    if (catalogModel.variant.isEmpty() && !config.transcription.modelId.startsWith(QStringLiteral("custom:"))) {
        QMessageBox::information(this, tr("Model no longer supported"),
            tr("The selected model belongs to the old engine set. Choose an equivalent GGUF model on the Models page."));
        openModels();
        return;
    }

    if (m_model->rowCount() > 0) {
        if (QMessageBox::question(this, tr("Replace subtitles"),
                tr("Existing subtitles will be cleared. Continue?"),
                QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes) return;
    }

    m_model->clear();
    m_activeGlossary = config.transcription.useGlossary
        ? Glossary::load() : QList<GlossaryEntry>{};

    TranscriptionJob job;
    job.modelPath = modelInfo.absoluteFilePath();
    job.cliPath = cli;
    job.runtimeDir = BackendCatalog::runtimeDirectory(usedVariant);
    job.language = config.transcription.language;
    job.computeDevice = config.transcription.computeDevice;
    if (usedVariant == QLatin1String("standard")
        && job.computeDevice.compare(QLatin1String("cuda"), Qt::CaseInsensitive) == 0) {
        job.computeDevice = QStringLiteral("auto");
        QMessageBox::information(this, tr("CUDA runtime not installed"),
            tr("The installed CPU + Vulkan runtime cannot use CUDA. This job will use CPU or Vulkan. Install the CUDA runtime on the Models page to use the NVIDIA backend."));
    } else if (usedVariant == QLatin1String("cuda")
               && job.computeDevice.compare(QLatin1String("vulkan"), Qt::CaseInsensitive) == 0) {
        job.computeDevice = QStringLiteral("cuda");
    }
    job.threads = config.transcription.threads;
    job.translate = config.transcription.translate && catalogModel.supportsTranslate;
    job.useGlossary = config.transcription.useGlossary;
    job.customPrompt = config.transcription.customPrompt;
    job.nativeTimestamps = catalogModel.supportsTimestamps;
    job.maxAudioSeconds = catalogModel.maxAudioSeconds;

    m_transcriber->transcribe(m_currentVideoPath, job);
    m_stopTranscribeButton->show();
    m_fileTranscribeBtn->setEnabled(false);
    beginTask();
    setProgress(0, tr("Preparing transcription…"));
}

void MainWindow::onTranscriptionProgress(int pct, const QString &message)
{
    setProgress(pct, message);
}

void MainWindow::onEntriesReady(const QList<SubtitleEntry> &entries)
{
    QList<SubtitleEntry> localized = entries;
    if (!m_activeGlossary.isEmpty()) {
        for (SubtitleEntry &entry : localized)
            entry.text = Glossary::applyToText(m_activeGlossary, entry.text);
    }
    m_model->appendEntries(localized);
}

void MainWindow::onTranscriptionFinished(bool ok, const QString &error)
{
    m_stopTranscribeButton->hide();
    m_fileTranscribeBtn->setEnabled(true);
    endTask();
    m_model->reIndex();
    if (!ok) {
        if (m_transcriber->stopRequested()) updateStatusBar(tr("已由使用者停止轉寫。"));
        else QMessageBox::warning(this, tr("Transcription failed"), error);
    } else {
        updateStatusBar(tr("%1 subtitles generated").arg(m_model->rowCount()));
    }
    refreshTranscriptionAvailability();
}

void MainWindow::stopTranscription()
{
    if (!m_transcriber || !m_transcriber->isBusy()) return;
    updateStatusBar(tr("Stopping transcription…"));
    m_transcriber->stop();
}

void MainWindow::startTranslation()
{
    if (m_model->rowCount() == 0) {
        QMessageBox::information(this, tr("No subtitles"), tr("There are no subtitles to translate."));
        return;
    }
    if (hasActiveTask()) return;
    m_translator->translate(m_model->entries(), AppConfig::instance().translation);
    beginTask();
    m_model->style().bilingualEnabled = true;
}

void MainWindow::onTranslationBatch(int startIdx, QStringList translations)
{
    for (int i = 0; i < translations.size(); ++i) {
        const int row = startIdx + i;
        if (row < m_model->rowCount()) m_model->entryAt(row).translation = translations.at(i);
    }
    emit m_model->entriesChanged();
    m_waveform->update();
}

void MainWindow::showTranslationPreview()
{
    if (m_model->rowCount() == 0) {
        QMessageBox::information(this, tr("No subtitles"), tr("There are no translations to preview."));
        return;
    }
    TranslationPreviewDialog dialog(m_model->entries(), this);
    if (dialog.exec() == QDialog::Accepted) {
        const auto updated = dialog.updatedEntries();
        for (int i = 0; i < updated.size() && i < m_model->rowCount(); ++i)
            m_model->entryAt(i).translation = updated.at(i).translation;
        emit m_model->entriesChanged();
        m_waveform->update();
    }
}

void MainWindow::startSubtitleCorrection()
{
    if (!m_model || m_model->rowCount() == 0) {
        QMessageBox::information(this, tr("No subtitles"), tr("There are no subtitles to correct."));
        return;
    }
    if (hasActiveTask()) return;
    const auto &config = AppConfig::instance();
    CorrectionParams params = config.correction;
    if (params.apiKey.trimmed().isEmpty()) params.apiKey = config.translation.apiKey;
    if (params.ollamaUrl.trimmed().isEmpty()) params.ollamaUrl = config.translation.ollamaUrl;
    if (params.ollamaModel.trimmed().isEmpty()) params.ollamaModel = config.translation.ollamaModel;
    if (params.geminiModel.trimmed().isEmpty()) params.geminiModel = config.translation.geminiModel;
    if ((params.backend == CorrectionBackend::OpenAI
         || params.backend == CorrectionBackend::Anthropic
         || params.backend == CorrectionBackend::Gemini)
        && params.apiKey.trimmed().isEmpty()) {
        QMessageBox::information(this, tr("API key required"),
            tr("Configure an API key in Settings → Translation services."));
        openSettings();
        return;
    }
    m_model->beginTimelineEdit();
    m_corrector->correct(m_model->entries(), params);
    beginTask();
    setProgress(0, tr("Preparing AI correction…"));
}

void MainWindow::onSubtitleCorrected(int index, QString text)
{
    if (index >= 0 && index < m_model->rowCount()) m_model->entryAt(index).text = text;
}

void MainWindow::onCorrectionFinished(bool ok, const QString &error)
{
    endTask();
    if (!ok) QMessageBox::warning(this, tr("Correction failed"), error);
    else {
        emit m_model->entriesChanged();
        m_waveform->update();
        updateStatusBar(tr("AI correction complete"));
    }
}

void MainWindow::checkForUpdatesManually()
{
    if (!m_appUpdate || m_appUpdate->isChecking()) return;
    if (m_settingsPage)
        m_settingsPage->setUpdateCheckStatus(tr("Checking for updates…"), true);
    const auto &cfg = AppConfig::instance().update;
    m_appUpdate->check(cfg.repoOwner, cfg.repoName, true);
}

void MainWindow::showUpdateDialog()
{
    if (m_availableRelease.version.isEmpty() && m_availableRelease.tagName.isEmpty()) return;
    if (!m_updateDialog) {
        m_updateDialog = new UpdateDialog(this);
        m_updateDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_updateDialog, &UpdateDialog::installRequested, this, [this](const AppReleaseInfo &release) {
            if (!m_appUpdater) return;
            if (hasActiveTask()) {
                if (m_updateDialog)
                    m_updateDialog->showError(tr("Finish or cancel the active task before installing an update."));
                return;
            }
            if (m_updateDialog) m_updateDialog->setInstalling(true);
            m_appUpdater->startInstall(release);
            updateWorkspaceActions();
        });
        connect(m_updateDialog, &UpdateDialog::skipRequested, this, [this](const QString &tag) {
            auto &config = AppConfig::instance();
            config.update.skippedVersion = tag;
            config.save();
            if (m_updatePillBtn) m_updatePillBtn->hide();
        });
        connect(m_updateDialog, &UpdateDialog::cancelRequested, this, [this] {
            if (m_appUpdater && m_appUpdater->isBusy()) m_appUpdater->cancel();
        });
    }
    m_updateDialog->setRelease(m_availableRelease);
    m_updateDialog->setInstalling(m_appUpdater && m_appUpdater->isBusy());
    m_updateDialog->show();
    m_updateDialog->raise();
    m_updateDialog->activateWindow();
}

void MainWindow::onAppUpdateCheckFinished(bool ok, bool updateAvailable, bool manual,
                                          const AppReleaseInfo &release,
                                          const QString &error)
{
    if (!ok) {
        if (m_settingsPage)
            m_settingsPage->setUpdateCheckStatus(
                error.isEmpty() ? tr("Update check failed.") : tr("Update check failed: %1").arg(error.left(80)),
                false);
        if (manual) {
            QMessageBox::warning(this, tr("Update check failed"),
                                 error.isEmpty() ? tr("Could not reach GitHub Releases.") : error);
        } else if (!error.isEmpty()) {
            updateStatusBar(tr("Update check failed: %1").arg(error.left(80)));
        }
        return;
    }

    if (!updateAvailable) {
        m_availableRelease = AppReleaseInfo{};
        if (m_updatePillBtn) m_updatePillBtn->hide();
        const QString upToDateMsg = tr("You are running the latest version (%1).")
                                        .arg(QStringLiteral(APP_VERSION));
        if (m_settingsPage) m_settingsPage->setUpdateCheckStatus(upToDateMsg, false);
        if (manual) QMessageBox::information(this, tr("Up to date"), upToDateMsg);
        return;
    }

    m_availableRelease = release;
    const QString shownLatest = release.tagName.isEmpty() ? release.version : release.tagName;
    if (m_settingsPage)
        m_settingsPage->setUpdateCheckStatus(tr("Update available: %1").arg(shownLatest), false);

    auto &config = AppConfig::instance();
    if (!manual && shownLatest == config.update.skippedVersion)
        return;

    if (m_updatePillBtn) {
        m_updatePillBtn->setText(tr("Update %1").arg(shownLatest));
        m_updatePillBtn->setToolTip(tr("Click to review and install %1").arg(shownLatest));
        m_updatePillBtn->show();
    }
    showUpdateDialog();
}

void MainWindow::startExport()
{
    if (m_model->rowCount() == 0) {
        QMessageBox::information(this, tr("No subtitles"), tr("There are no subtitles to export."));
        return;
    }
    if (hasActiveTask()) return;
    SimpleExportDialog dialog(m_model, m_currentVideoPath, m_videoDurationMs, this);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto result = dialog.result();
    m_model->style().bilingualEnabled = result.bilingual;

    if (result.action == SimpleExportDialog::Action::ExportMP4) {
        if (m_currentVideoPath.isEmpty() || !QFileInfo(m_currentVideoPath).isFile()) {
            QMessageBox::information(this, tr("Video required"),
                tr("Load a video before exporting a finished video."));
            return;
        }
        const QString output = QFileDialog::getSaveFileName(this, tr("Save finished video"), {},
            tr("MP4 video (*.mp4)"));
        if (output.isEmpty()) return;
        if (QFileInfo(m_currentVideoPath).absoluteFilePath().compare(
                QFileInfo(output).absoluteFilePath(), Qt::CaseInsensitive) == 0) {
            QMessageBox::warning(this, tr("Invalid output"),
                tr("The output cannot overwrite the input video."));
            return;
        }
        ExportParams params;
        params.inputVideo = m_currentVideoPath;
        params.outputPath = output;
        params.burnSubtitles = true;
        params.bilingualBurn = result.bilingual;
        params.srtOnly = false;
        params.transparentProres = false;
        if (result.qualityIndex == 0) { params.crf = 18; params.preset = "slow"; }
        else if (result.qualityIndex == 2) { params.crf = 28; params.preset = "fast"; }
        else { params.crf = 23; params.preset = "medium"; }
        params.videoCodec = "libx264";
        params.audioBitrate = 192;
        params.style = m_model->style();
        params.ffmpegPath = AppConfig::instance().paths.ffmpegPath;
        m_exporter->startExport(params, m_model->entries());
        beginTask();
    } else if (result.action == SimpleExportDialog::Action::ExportTransparent) {
        const QString output = QFileDialog::getSaveFileName(this, tr("Save transparent subtitle video"), {},
            tr("MOV video (*.mov)"));
        if (output.isEmpty()) return;
        ExportParams params;
        params.inputVideo = m_currentVideoPath;
        params.outputPath = output;
        params.burnSubtitles = true;
        params.bilingualBurn = result.bilingual;
        params.srtOnly = false;
        params.transparentProres = true;
        params.style = m_model->style();
        params.ffmpegPath = AppConfig::instance().paths.ffmpegPath;
        m_exporter->startExport(params, m_model->entries());
        beginTask();
    }
}

void MainWindow::startAdvancedExport()
{
    if (m_model->rowCount() == 0) {
        QMessageBox::information(this, tr("No subtitles"), tr("There are no subtitles to export."));
        return;
    }
    if (hasActiveTask()) return;
    ExportDialog dialog(m_model->style(), this);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto result = dialog.result();
    m_model->style().bilingualEnabled = result.bilingualBurn;
    if (!result.srtOnly && (m_currentVideoPath.isEmpty() || !QFileInfo(m_currentVideoPath).isFile())) {
        QMessageBox::information(this, tr("Video required"),
            tr("Open a video before exporting a burned video."));
        return;
    }
    const QString filter = result.srtOnly ? tr("SRT (*.srt)") : tr("MP4 video (*.mp4)");
    const QString output = QFileDialog::getSaveFileName(this, tr("Save output"), {}, filter);
    if (output.isEmpty()) return;
    if (QFileInfo(m_currentVideoPath).absoluteFilePath().compare(
            QFileInfo(output).absoluteFilePath(), Qt::CaseInsensitive) == 0) {
        QMessageBox::warning(this, tr("Invalid output"),
            tr("The output must be different from the input video."));
        return;
    }
    ExportParams params;
    params.inputVideo = m_currentVideoPath;
    params.outputPath = output;
    params.burnSubtitles = result.burnSubtitles;
    params.bilingualBurn = result.bilingualBurn;
    params.srtOnly = result.srtOnly;
    params.transparentProres = false;
    params.videoCodec = result.videoCodec;
    params.crf = result.crf;
    params.preset = result.preset;
    params.audioBitrate = result.audioBitrate;
    params.style = m_model->style();
    params.ffmpegPath = AppConfig::instance().paths.ffmpegPath;
    m_exporter->startExport(params, m_model->entries());
    beginTask();
}

void MainWindow::onExportFinished(bool ok, const QString &error)
{
    endTask();
    if (!ok) QMessageBox::critical(this, tr("Export failed"), error);
    else {
        QMessageBox::information(this, tr("Done"), tr("Export successful."));
        updateStatusBar(tr("Export complete"));
    }
}

void MainWindow::openSmartSplit()
{
    if (m_model->rowCount() == 0) {
        QMessageBox::information(this, tr("No subtitles"),
            tr("Transcribe or import subtitles before using smart split."));
        return;
    }
    SmartSplitDialog dialog(m_model->rowCount(), this);
    connect(&dialog, &SmartSplitDialog::applied, this, [this](const RefineParams &params) {
        const auto previous = m_model->entries();
        const auto refined = SubtitleRefiner::refine(previous, params);
        if (refined.isEmpty()) return;
        m_model->setEntries(refined);
        updateStatusBar(tr("Smart split: %1 → %2 subtitles").arg(previous.size()).arg(refined.size()));
    });
    dialog.exec();
}

void MainWindow::openCutAlign()
{
    if (m_currentVideoPath.isEmpty()) {
        QMessageBox::information(this, tr("No video"), tr("Open a video first."));
        return;
    }
    CutAlignDialog dialog(m_currentVideoPath, AppConfig::instance().paths.ffmpegPath,
                          m_videoDurationMs, m_model->rowCount(), this);
    connect(&dialog, &CutAlignDialog::requestAlign, this,
            [this](const QVector<qint64> &cuts, qint64 toleranceMs) {
        auto entries = m_model->entries();
        SubtitleRefiner::snapToCuts(entries, cuts, toleranceMs);
        m_model->setEntries(entries);
        m_waveform->setCuts(cuts);
        updateStatusBar(tr("Aligned to %1 scene cuts").arg(cuts.size()));
    });
    dialog.exec();
}

void MainWindow::ensureRuntimeBackend()
{
    const bool installed = !BackendCatalog::installedVariants().isEmpty();
    auto &config = AppConfig::instance();
    config.system.onboardingDone = true;
    config.save();
    if (!installed) updateStatusBar(tr("Install the runtime and choose a model in Models."));
}

void MainWindow::openModels()
{
    if (!m_modelsPage) {
        m_modelsPage = new ModelManagerPage(m_pages);
        connect(m_modelsPage, &ModelManagerPage::modelSelectionChanged, this, [this] {
            refreshLanguageChoices();
            refreshTranscriptionAvailability();
        });
        m_pages->addWidget(m_modelsPage);
    }
    showPage(m_modelsPage);
    updateStatusBar(tr("Models"));
}

void MainWindow::openSettings()
{
    if (!m_settingsPage) createSettingsPage();
    showPage(m_settingsPage);
    updateStatusBar(tr("Settings"));
}

void MainWindow::showWorkspace()
{
    showPage(m_workspacePage);
    updateStatusBar(tr("Ready"));
}

void MainWindow::updateStatusBar(const QString &message)
{
    if (m_statusLabel) m_statusLabel->setText(message);
    setStatusDot(hasActiveTask() ? "busy" : "ready");
    if (m_readyText) m_readyText->setText(hasActiveTask() ? tr("Working…") : tr("Ready"));
}

void MainWindow::setStatusDot(const char *state)
{
    if (!m_statusDot) return;
    if (m_statusDot->property("state").toString() == QLatin1String(state)) return;
    m_statusDot->setProperty("state", QString::fromLatin1(state));
    m_statusDot->style()->unpolish(m_statusDot);
    m_statusDot->style()->polish(m_statusDot);
}

void MainWindow::setProgress(int pct, const QString &message)
{
    if (m_progressBar) {
        if (pct < 0) {
            m_progressBar->setRange(0, 0);
            m_progressBar->setValue(0);
        } else {
            m_progressBar->setRange(0, 100);
            m_progressBar->setValue(qBound(0, pct, 100));
        }
        m_progressBar->show();
    }
    if (m_statusLabel) m_statusLabel->setText(message);
    setStatusDot("busy");
    if (m_readyText) m_readyText->setText(tr("Working…"));
}

void MainWindow::onRightToolbarPage(int page)
{
    if (m_rightStack) m_rightStack->setCurrentIndex(page);
    if (page == 1 && m_styleCard && m_model) m_styleCard->setStyle(m_model->style());
    if (page == 2 && m_glossCard) m_glossCard->reload();
    if (page == 3 && m_promptCard) m_promptCard->reload();
}

void MainWindow::onStyleCardChanged(const SubtitleStyle &style)
{
    if (!m_model) return;
    m_model->style() = style;
    if (m_videoPreview) m_videoPreview->setSubtitleStyle(style);
}

void MainWindow::onSubtitlePositionEdited()
{
    updateStatusBar(tr("Subtitle position updated"));
    if (!m_model || !m_styleCard) return;
    m_styleCard->setStyle(m_model->style());
    if (m_model->style().posY >= 0.0) m_styleCard->markPositionCustom();
}

void MainWindow::onPromptCardChanged()
{
    updateStatusBar(tr("Prompt saved; it applies to the next transcription."));
}

void MainWindow::onGlossaryCardChanged()
{
    if (!AppConfig::instance().transcription.useGlossary || !m_model || m_model->rowCount() == 0) {
        updateStatusBar(tr("Glossary saved."));
        return;
    }
    const auto glossary = Glossary::load();
    if (glossary.isEmpty()) return;
    m_model->beginTimelineEdit();
    for (int i = 0; i < m_model->rowCount(); ++i)
        m_model->entryAt(i).text = Glossary::applyToText(glossary, m_model->entryAt(i).text);
    emit m_model->entriesChanged();
    updateStatusBar(tr("Glossary applied to existing subtitles."));
}

bool MainWindow::hasActiveTask() const
{
    return m_transcriber->isBusy() || m_translator->isBusy()
        || m_corrector->isBusy() || m_exporter->isBusy()
        || (m_appUpdater && m_appUpdater->isBusy());
}

void MainWindow::updateTaskPowerRequest(bool active)
{
    if (active) ++m_activeTasks;
    else m_activeTasks = qMax(0, m_activeTasks - 1);
    if (!AppConfig::instance().system.preventSleep) return;
#ifdef Q_OS_WIN
    if (m_activeTasks > 0)
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    else
        SetThreadExecutionState(ES_CONTINUOUS);
#elif defined(Q_OS_MACOS)
    if (m_activeTasks > 0 && m_sleepAssertionId == 0) {
        IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleDisplaySleep,
                                    kIOPMAssertionLevelOn,
                                    CFSTR("Yumu Studio active media task"),
                                    &m_sleepAssertionId);
    } else if (m_activeTasks == 0 && m_sleepAssertionId != 0) {
        IOPMAssertionRelease(m_sleepAssertionId);
        m_sleepAssertionId = 0;
    }
#else
    Q_UNUSED(active);
#endif
}

void MainWindow::beginTask()
{
    updateTaskPowerRequest(true);
    m_progressBar->show();
    updateStatusBar(tr("Working…"));
    updateWorkspaceActions();
}

void MainWindow::endTask()
{
    updateTaskPowerRequest(false);
    m_progressBar->hide();
    setStatusDot("ready");
    if (m_readyText) m_readyText->setText(tr("Ready"));
    updateWorkspaceActions();
}
