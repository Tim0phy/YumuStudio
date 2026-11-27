#include "settingsdialog.h"

#include "appupdatechecker.h"
#include "uilanguage.h"
#include "uitheme.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace {
QLabel *muted(const QString &text, QWidget *parent = nullptr)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName("secondaryText");
    label->setWordWrap(true);
    return label;
}

QWidget *pageScroll(QWidget *content)
{
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(content);
    return scroll;
}

void addToggle(QVBoxLayout *layout, const QString &title, const QString &description,
               QCheckBox *check, QWidget *parent)
{
    auto *row = new QWidget(parent);
    auto *line = new QHBoxLayout(row);
    line->setContentsMargins(0, 4, 0, 4);
    auto *text = new QVBoxLayout;
    text->setSpacing(1);
    auto *label = new QLabel(title, row);
    label->setObjectName("rowTitle");
    text->addWidget(label);
    text->addWidget(muted(description, row));
    line->addLayout(text, 1);
    line->addWidget(check);
    layout->addWidget(row);
}

QWidget *pathRow(QLineEdit *edit, const QString &title, bool directory, QWidget *parent)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *browse = new QPushButton(QObject::tr("Browse…"), row);
    browse->setObjectName("secondaryButton");
    QObject::connect(browse, &QPushButton::clicked, row, [edit, title, directory] {
        const QString path = directory
            ? QFileDialog::getExistingDirectory(nullptr, title, edit->text())
            : QFileDialog::getOpenFileName(nullptr, title, edit->text(),
                                           QObject::tr("Executable (*.exe);;All files (*.*)"));
        if (!path.isEmpty()) edit->setText(QDir::toNativeSeparators(path));
    });
    layout->addWidget(edit, 1);
    layout->addWidget(browse);
    return row;
}
} // namespace

SettingsDialog::SettingsDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Settings"));
    setMinimumSize(900, 640);
    setObjectName("settingsPage");
    buildUi();
    loadFromConfig();
}

QFrame *SettingsDialog::makeCard(const QString &title, const QString &description, QVBoxLayout **body)
{
    auto *card = new QFrame(this);
    card->setObjectName("surfaceCard");
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(22, 20, 22, 20);
    layout->setSpacing(12);
    auto *heading = new QLabel(title, card);
    heading->setObjectName("cardTitle");
    layout->addWidget(heading);
    if (!description.isEmpty()) layout->addWidget(muted(description, card));
    if (body) *body = layout;
    return card;
}

void SettingsDialog::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *body = new QHBoxLayout;
    body->setContentsMargins(20, 20, 20, 0);
    body->setSpacing(20);

    auto *sidebar = new QFrame(this);
    sidebar->setObjectName("settingsSidebar");
    sidebar->setFixedWidth(200);
    auto *sideLayout = new QVBoxLayout(sidebar);
    sideLayout->setContentsMargins(14, 18, 14, 18);
    sideLayout->setSpacing(4);
    auto *brand = new QLabel(QStringLiteral("Yumu"), sidebar);
    brand->setObjectName("brandTitle");
    sideLayout->addWidget(brand);
    sideLayout->addWidget(muted(tr("Settings"), sidebar));
    sideLayout->addSpacing(18);

    const QStringList labels = {tr("General"), tr("Transcription"), tr("Translation"),
                                tr("Storage & network"), tr("About")};
    for (int i = 0; i < labels.size(); ++i) {
        auto *button = new QPushButton(labels.at(i), sidebar);
        button->setObjectName("navButton");
        button->setCheckable(true);
        button->setAutoExclusive(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumHeight(38);
        connect(button, &QPushButton::clicked, this, [this, i] { showPage(i); });
        m_navButtons << button;
        sideLayout->addWidget(button);
    }
    sideLayout->addStretch();
    body->addWidget(sidebar);

    m_pages = new QStackedWidget(this);
    m_pages->addWidget(pageScroll(buildGeneralPage()));
    m_pages->addWidget(pageScroll(buildTranscriptionPage()));
    m_pages->addWidget(pageScroll(buildTranslationPage()));
    m_pages->addWidget(pageScroll(buildStorageNetworkPage()));
    m_pages->addWidget(pageScroll(buildAboutPage()));
    body->addWidget(m_pages, 1);
    root->addLayout(body, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Save)->setText(tr("Save settings"));
    buttons->button(QDialogButtonBox::Save)->setObjectName("primaryButton");
    buttons->button(QDialogButtonBox::Cancel)->setObjectName("secondaryButton");
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::saveAndAccept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    if (buttons->layout()) buttons->layout()->setContentsMargins(20, 12, 20, 18);
    root->addWidget(buttons);
    showPage(GeneralPageIndex);
}

QWidget *SettingsDialog::buildGeneralPage()
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 8);
    layout->setSpacing(16);

    QVBoxLayout *body = nullptr;
    auto *appearance = makeCard(tr("Appearance and language"),
        tr("Theme and interface language apply immediately after saving."), &body);
    auto *form = new QFormLayout;
    m_uiLanguage = new QComboBox(appearance);
    m_uiLanguage->addItem(QStringLiteral("繁體中文"), "zh");
    m_uiLanguage->addItem(QStringLiteral("English"), "en");
    m_theme = new QComboBox(appearance);
    m_theme->addItem(tr("Light"), "light");
    m_theme->addItem(tr("Dark"), "dark");
    form->addRow(tr("Interface language"), m_uiLanguage);
    form->addRow(tr("Theme"), m_theme);
    body->addLayout(form);
    layout->addWidget(appearance);

    body = nullptr;
    auto *preview = makeCard(tr("Preview"),
        tr("Preview settings never change the exported video quality."), &body);
    m_previewLowRes = new QCheckBox(tr("Performance preview"), preview);
    m_previewWidth = new QComboBox(preview);
    m_previewWidth->addItem("480p", 480);
    m_previewWidth->addItem("640p", 640);
    m_previewWidth->addItem("720p", 720);
    m_previewWidth->addItem("960p", 960);
    m_previewFps = new QComboBox(preview);
    m_previewFps->addItem("15 fps", 15);
    m_previewFps->addItem("24 fps", 24);
    m_previewFps->addItem("30 fps", 30);
    m_previewHardware = new QCheckBox(tr("Hardware video decoding"), preview);
    auto *previewForm = new QFormLayout;
    previewForm->addRow(m_previewLowRes);
    previewForm->addRow(tr("Preview resolution"), m_previewWidth);
    previewForm->addRow(tr("Frame rate"), m_previewFps);
    previewForm->addRow(m_previewHardware);
    body->addLayout(previewForm);
    layout->addWidget(preview);

    body = nullptr;
    auto *behaviour = makeCard(tr("Behaviour"), tr("Updates, sleep prevention and correction learning."), &body);
    m_checkUpdates = new QCheckBox(tr("Check engine/model updates"), behaviour);
    m_checkAppUpdates = new QCheckBox(tr("Check for Yumu Studio updates"), behaviour);
    m_preventSleep = new QCheckBox(tr("Prevent sleep during long jobs"), behaviour);
    m_learnMistakes = new QCheckBox(tr("Learn repeatedly corrected terms"), behaviour);
    m_mistakeThreshold = new QSpinBox(behaviour);
    m_mistakeThreshold->setRange(2, 20);
    m_mistakeThreshold->setSuffix(tr(" corrections"));
    body->addWidget(m_checkUpdates);
    body->addWidget(m_checkAppUpdates);
    body->addWidget(m_preventSleep);
    body->addWidget(m_learnMistakes);
    auto *learnForm = new QFormLayout;
    learnForm->addRow(tr("Auto-add after"), m_mistakeThreshold);
    body->addLayout(learnForm);
    layout->addWidget(behaviour);
    layout->addStretch();
    return content;
}

QWidget *SettingsDialog::buildTranscriptionPage()
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 8);
    layout->setSpacing(16);

    QVBoxLayout *body = nullptr;
    auto *decoding = makeCard(tr("Decoding"),
        tr("One transcribe.cpp runtime handles every installed GGUF model."), &body);
    m_threads = new QSpinBox(decoding);
    m_threads->setRange(0, 128);
    m_threads->setSpecialValueText(tr("Automatic"));
    m_translate = new QCheckBox(tr("Translate to English when the model supports it"), decoding);
    m_useGlossary = new QCheckBox(tr("Use glossary as vocabulary and post-processing"), decoding);
    auto *form = new QFormLayout;
    form->addRow(tr("CPU threads"), m_threads);
    body->addLayout(form);
    body->addWidget(m_translate);
    body->addWidget(m_useGlossary);
    body->addWidget(muted(tr("Language and the active model are chosen in the workspace and Models page. Models without native timestamps use speech-region timing."), decoding));
    layout->addWidget(decoding);

    body = nullptr;
    auto *paths = makeCard(tr("Runtime paths"),
        tr("Leave a field empty to use the managed runtime and model folders."), &body);
    m_cliPath = new QLineEdit(paths);
    m_cliPath->setPlaceholderText(tr("Managed by the Models page"));
    m_modelRoot = new QLineEdit(paths);
    m_engineRoot = new QLineEdit(paths);
    auto *pathForm = new QFormLayout;
    pathForm->addRow(tr("Transcription engine"), pathRow(m_cliPath, tr("Select yumu-transcribe.exe"), false, paths));
    pathForm->addRow(tr("Model folder"), pathRow(m_modelRoot, tr("Select model folder"), true, paths));
    pathForm->addRow(tr("Runtime folder"), pathRow(m_engineRoot, tr("Select runtime folder"), true, paths));
    body->addLayout(pathForm);
    layout->addWidget(paths);
    layout->addStretch();
    return content;
}

QWidget *SettingsDialog::buildTranslationPage()
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 8);
    layout->setSpacing(16);

    QVBoxLayout *body = nullptr;
    auto *translation = makeCard(tr("Translation service"),
        tr("API keys are protected with Windows DPAPI."), &body);
    m_translationBackend = new QComboBox(translation);
    m_translationBackend->addItem(QStringLiteral("OpenAI"), int(TranslationBackend::OpenAI));
    m_translationBackend->addItem(QStringLiteral("Anthropic"), int(TranslationBackend::Anthropic));
    m_translationBackend->addItem(QStringLiteral("Ollama"), int(TranslationBackend::Ollama));
    m_translationBackend->addItem(QStringLiteral("Gemini"), int(TranslationBackend::Gemini));
    m_translationApiKey = new QLineEdit(translation);
    m_translationApiKey->setEchoMode(QLineEdit::Password);
    m_targetLanguage = new QLineEdit(translation);
    m_ollamaUrl = new QLineEdit(translation);
    m_ollamaModel = new QLineEdit(translation);
    m_geminiModel = new QComboBox(translation);
    m_geminiModel->setEditable(true);
    m_geminiModel->addItems({QStringLiteral("gemini-2.0-flash"), QStringLiteral("gemini-2.5-flash"),
                             QStringLiteral("gemini-2.5-pro")});
    auto *form = new QFormLayout;
    form->addRow(tr("Backend"), m_translationBackend);
    form->addRow(tr("API key"), m_translationApiKey);
    form->addRow(tr("Target language"), m_targetLanguage);
    form->addRow(tr("Ollama URL"), m_ollamaUrl);
    form->addRow(tr("Ollama model"), m_ollamaModel);
    form->addRow(tr("Gemini model"), m_geminiModel);
    body->addLayout(form);
    layout->addWidget(translation);

    body = nullptr;
    auto *correction = makeCard(tr("AI subtitle correction"),
        tr("Correct recognition errors while preserving the original timing."), &body);
    m_correctionBackend = new QComboBox(correction);
    m_correctionBackend->addItem(QStringLiteral("OpenAI"), int(CorrectionBackend::OpenAI));
    m_correctionBackend->addItem(QStringLiteral("Anthropic"), int(CorrectionBackend::Anthropic));
    m_correctionBackend->addItem(QStringLiteral("Ollama"), int(CorrectionBackend::Ollama));
    m_correctionBackend->addItem(QStringLiteral("Gemini"), int(CorrectionBackend::Gemini));
    m_correctionApiKey = new QLineEdit(correction);
    m_correctionApiKey->setEchoMode(QLineEdit::Password);
    m_correctionOllamaUrl = new QLineEdit(correction);
    m_correctionOllamaModel = new QLineEdit(correction);
    m_correctionGeminiModel = new QComboBox(correction);
    m_correctionGeminiModel->setEditable(true);
    m_correctionGeminiModel->addItems({QStringLiteral("gemini-2.0-flash"),
                                       QStringLiteral("gemini-2.5-flash"),
                                       QStringLiteral("gemini-2.5-pro")});
    m_correctionBatchSize = new QSpinBox(correction);
    m_correctionBatchSize->setRange(1, 100);
    m_correctionInstruction = new QLineEdit(correction);
    m_correctionInstruction->setPlaceholderText(tr("Optional instruction, e.g. keep Hong Kong names unchanged"));
    auto *correctionForm = new QFormLayout;
    correctionForm->addRow(tr("Backend"), m_correctionBackend);
    correctionForm->addRow(tr("API key"), m_correctionApiKey);
    correctionForm->addRow(tr("Ollama URL"), m_correctionOllamaUrl);
    correctionForm->addRow(tr("Ollama model"), m_correctionOllamaModel);
    correctionForm->addRow(tr("Gemini model"), m_correctionGeminiModel);
    correctionForm->addRow(tr("Subtitles per request"), m_correctionBatchSize);
    correctionForm->addRow(tr("Custom instruction"), m_correctionInstruction);
    body->addLayout(correctionForm);
    layout->addWidget(correction);
    layout->addStretch();
    return content;
}

QWidget *SettingsDialog::buildStorageNetworkPage()
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 8);
    layout->setSpacing(16);

    QVBoxLayout *body = nullptr;
    auto *storage = makeCard(tr("Storage and FFmpeg"),
        tr("Temporary media is removed automatically after every job."), &body);
    m_ffmpegPath = new QLineEdit(storage);
    m_customTemp = new QCheckBox(tr("Use a custom temporary folder"), storage);
    m_tempPath = new QLineEdit(storage);
    auto *form = new QFormLayout;
    form->addRow(QStringLiteral("FFmpeg"), pathRow(m_ffmpegPath, tr("Select ffmpeg.exe"), false, storage));
    body->addLayout(form);
    body->addWidget(m_customTemp);
    body->addWidget(m_tempPath);
    connect(m_customTemp, &QCheckBox::toggled, m_tempPath, &QWidget::setEnabled);
    layout->addWidget(storage);

    body = nullptr;
    auto *network = makeCard(tr("Network"),
        tr("Model downloads always require HTTPS and a trusted SHA-256 digest."), &body);
    m_proxyMode = new QComboBox(network);
    m_proxyMode->addItem(tr("System proxy"), 0);
    m_proxyMode->addItem(tr("No proxy"), 1);
    m_proxyMode->addItem(tr("Manual proxy"), 2);
    m_proxyHost = new QLineEdit(network);
    m_proxyPort = new QSpinBox(network);
    m_proxyPort->setRange(0, 65535);
    auto *networkForm = new QFormLayout;
    networkForm->addRow(tr("Proxy mode"), m_proxyMode);
    networkForm->addRow(tr("Host"), m_proxyHost);
    networkForm->addRow(tr("Port"), m_proxyPort);
    body->addLayout(networkForm);
    layout->addWidget(network);
    layout->addStretch();
    return content;
}

QWidget *SettingsDialog::buildAboutPage()
{
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 8);
    auto *card = makeCard(tr("Yumu Studio"), tr("Local subtitle workstation for Windows."), nullptr);
    auto *description = muted(tr("Qt 6 desktop app · transcribe.cpp inference · FFmpeg export.\n\nSpeech recognition, models and subtitle data stay on this computer. Translation and AI correction run only when you configure and start them."), card);
    card->layout()->addWidget(description);
    auto *version = new QLabel(tr("Version %1").arg(QStringLiteral(APP_VERSION)), card);
    version->setObjectName("secondaryText");
    card->layout()->addWidget(version);
    layout->addWidget(card);
    layout->addStretch();
    return content;
}

void SettingsDialog::showPage(int index)
{
    if (!m_pages || index < 0 || index >= m_pages->count()) return;
    m_pages->setCurrentIndex(index);
    for (int i = 0; i < m_navButtons.size(); ++i) m_navButtons.at(i)->setChecked(i == index);
    if (index == AboutPageIndex) {
        // no-op: the About page is static
    }
}

void SettingsDialog::loadFromConfig()
{
    const auto &config = AppConfig::instance();
    m_uiLanguage->setCurrentIndex(qMax(0, m_uiLanguage->findData(config.system.language)));
    m_theme->setCurrentIndex(qMax(0, m_theme->findData(config.system.theme)));
    m_checkUpdates->setChecked(config.system.checkUpdates);
    m_checkAppUpdates->setChecked(config.update.enabled);
    m_preventSleep->setChecked(config.system.preventSleep);
    m_learnMistakes->setChecked(config.system.learnMistakes);
    m_mistakeThreshold->setValue(config.system.mistakeThreshold);
    m_previewLowRes->setChecked(config.preview.lowResPreview);
    m_previewWidth->setCurrentIndex(qMax(0, m_previewWidth->findData(config.preview.previewWidth)));
    m_previewFps->setCurrentIndex(qMax(0, m_previewFps->findData(config.preview.previewFpsCap)));
    m_previewHardware->setChecked(config.preview.hardwarePreview);
    m_threads->setValue(config.transcription.threads);
    m_translate->setChecked(config.transcription.translate);
    m_useGlossary->setChecked(config.transcription.useGlossary);
    m_cliPath->setText(config.paths.transcribeCliPath);
    m_modelRoot->setText(config.paths.modelRoot);
    m_engineRoot->setText(config.paths.engineRoot);

    m_translationBackend->setCurrentIndex(qMax(0, m_translationBackend->findData(int(config.translation.backend))));
    m_translationApiKey->setText(config.translation.apiKey);
    m_targetLanguage->setText(config.translation.targetLang);
    m_ollamaUrl->setText(config.translation.ollamaUrl);
    m_ollamaModel->setText(config.translation.ollamaModel);
    m_geminiModel->setCurrentText(config.translation.geminiModel);
    m_correctionBackend->setCurrentIndex(qMax(0, m_correctionBackend->findData(int(config.correction.backend))));
    m_correctionApiKey->setText(config.correction.apiKey);
    m_correctionOllamaUrl->setText(config.correction.ollamaUrl);
    m_correctionOllamaModel->setText(config.correction.ollamaModel);
    m_correctionGeminiModel->setCurrentText(config.correction.geminiModel);
    m_correctionBatchSize->setValue(config.correction.batchSize);
    m_correctionInstruction->setText(config.correction.customInstruction);

    m_ffmpegPath->setText(config.paths.ffmpegPath);
    m_customTemp->setChecked(config.system.useCustomTemp);
    m_tempPath->setText(config.system.tempPath);
    m_tempPath->setEnabled(config.system.useCustomTemp);
    m_proxyMode->setCurrentIndex(qMax(0, m_proxyMode->findData(config.system.proxyMode)));
    m_proxyHost->setText(config.system.proxyHost);
    m_proxyPort->setValue(config.system.proxyPort);
}

void SettingsDialog::saveAndAccept()
{
    auto &config = AppConfig::instance();
    const QString oldLanguage = config.system.language;
    const QString oldTheme = config.system.theme;
    const auto oldPreview = config.preview;

    config.paths = paths();
    config.transcription = transcriptionSettings();
    config.translation = translationParams();
    config.correction = correctionParams();
    config.system.language = m_uiLanguage->currentData().toString();
    config.system.theme = m_theme->currentData().toString();
    config.system.checkUpdates = m_checkUpdates->isChecked();
    config.system.preventSleep = m_preventSleep->isChecked();
    config.system.learnMistakes = m_learnMistakes->isChecked();
    config.system.mistakeThreshold = m_mistakeThreshold->value();
    config.system.useCustomTemp = m_customTemp->isChecked();
    config.system.tempPath = m_tempPath->text().trimmed();
    config.system.proxyMode = m_proxyMode->currentData().toInt();
    config.system.proxyHost = m_proxyHost->text().trimmed();
    config.system.proxyPort = m_proxyPort->value();
    config.update.enabled = m_checkAppUpdates->isChecked();
    config.preview.lowResPreview = m_previewLowRes->isChecked();
    config.preview.previewWidth = m_previewWidth->currentData().toInt();
    config.preview.previewFpsCap = m_previewFps->currentData().toInt();
    config.preview.hardwarePreview = m_previewHardware->isChecked();

    config.save();
    if (config.settings()->status() != QSettings::NoError) {
        QMessageBox::warning(this, tr("Settings"), tr("Cannot write the settings file."));
        return;
    }
    UiTheme::applyTheme(qApp, config.system.theme);
    UiLanguage::installTranslator(qApp);
    config.applyNetworkSettings();

    if (config.system.language != oldLanguage) emit languageChanged();
    if (config.system.theme != oldTheme) emit appearanceChanged();
    if (config.preview.lowResPreview != oldPreview.lowResPreview
        || config.preview.previewWidth != oldPreview.previewWidth
        || config.preview.previewFpsCap != oldPreview.previewFpsCap
        || config.preview.hardwarePreview != oldPreview.hardwarePreview)
        emit previewConfigChanged();
    accept();
}

AppPaths SettingsDialog::paths() const
{
    return {m_ffmpegPath->text().trimmed(), m_cliPath->text().trimmed(),
            m_modelRoot->text().trimmed(), m_engineRoot->text().trimmed()};
}

TranscriptionSettings SettingsDialog::transcriptionSettings() const
{
    TranscriptionSettings settings = AppConfig::instance().transcription;
    settings.threads = m_threads->value();
    settings.translate = m_translate->isChecked();
    settings.useGlossary = m_useGlossary->isChecked();
    return settings;
}

TranslationParams SettingsDialog::translationParams() const
{
    TranslationParams params;
    params.backend = static_cast<TranslationBackend>(m_translationBackend->currentData().toInt());
    params.apiKey = m_translationApiKey->text().trimmed();
    params.targetLang = m_targetLanguage->text().trimmed();
    params.ollamaUrl = m_ollamaUrl->text().trimmed();
    params.ollamaModel = m_ollamaModel->text().trimmed();
    params.geminiModel = m_geminiModel->currentText().trimmed();
    return params;
}

CorrectionParams SettingsDialog::correctionParams() const
{
    CorrectionParams params;
    params.backend = static_cast<CorrectionBackend>(m_correctionBackend->currentData().toInt());
    params.apiKey = m_correctionApiKey->text().trimmed();
    params.ollamaUrl = m_correctionOllamaUrl->text().trimmed();
    params.ollamaModel = m_correctionOllamaModel->text().trimmed();
    params.geminiModel = m_correctionGeminiModel->currentText().trimmed();
    params.batchSize = m_correctionBatchSize->value();
    params.customInstruction = m_correctionInstruction->text().trimmed();
    return params;
}
