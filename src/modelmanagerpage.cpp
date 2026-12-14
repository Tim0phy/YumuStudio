#include "modelmanagerpage.h"

#include "appconfig.h"
#include "backendcatalog.h"
#include "backendinstaller.h"
#include "localmodelmanager.h"
#include "modelcatalog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace {

QString sizeLabel(qint64 bytes)
{
    if (bytes <= 0) return {};
    const double mb = bytes / (1024.0 * 1024.0);
    return mb >= 1024.0 ? QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 1)
                        : QStringLiteral("%1 MB").arg(mb, 0, 'f', 0);
}

QString activeQuantFor(const CatalogModel &model, const QString &modelId)
{
    const int separator = modelId.lastIndexOf(QLatin1Char(':'));
    if (separator > 0 && model.variant == modelId.left(separator)) {
        const QString quant = modelId.mid(separator + 1);
        if (!model.quant(quant).filename.isEmpty()) return quant;
    }
    return model.recommendedQuant();
}

} // namespace

ModelManagerPage::ModelManagerPage(QWidget *parent) : QWidget(parent)
{
    m_installer = new BackendInstaller(this);
    m_models = new LocalModelManager(this);
    buildUi();

    connect(m_installer, &BackendInstaller::progressDetailed, this,
            [this](const QString &variant, int percent, const QString &stage) {
        Q_UNUSED(variant);
        m_runtimeProgress->show();
        m_runtimeProgress->setRange(0, 100);
        m_runtimeProgress->setValue(percent);
        m_catalogStatus->setText(stage);
    });
    connect(m_installer, &BackendInstaller::finished, this,
            [this](const QString &, bool ok, const QString &message) {
        m_runtimeProgress->hide();
        m_catalogStatus->setText(message);
        refreshRuntimes();
        refreshModels();
        if (!ok) QMessageBox::warning(this, tr("Runtime installation failed"), message);
    });
    connect(m_models, &LocalModelManager::progress, this,
            [this](const QString &, const QString &, qint64 received, qint64 total) {
        m_downloadProgress->show();
        m_downloadProgress->setRange(0, 100);
        m_downloadProgress->setValue(total > 0 ? int((received * 100) / total) : 0);
        m_catalogStatus->setText(tr("Downloading model… %1 / %2")
            .arg(sizeLabel(received), total > 0 ? sizeLabel(total) : QStringLiteral("?")));
    });
    connect(m_models, &LocalModelManager::finished, this,
            [this](const QString &variant, const QString &quant, bool ok, const QString &message) {
        m_downloadProgress->hide();
        m_catalogStatus->setText(message);
        if (ok) {
            auto &cfg = AppConfig::instance();
            cfg.transcription.modelId = variant + QLatin1Char(':') + quant;
            cfg.transcription.modelPath = LocalModelManager::modelPath(
                ModelCatalog::find(variant), quant, cfg.paths.modelRoot);
            cfg.save();
            emit modelSelectionChanged();
        }
        refreshModels();
        updateModelActions();
    });
    connect(m_models, &LocalModelManager::importFinished, this,
            [this](const QString &, bool ok, const QString &message) {
        m_catalogStatus->setText(ok ? tr("Custom GGUF imported.") : message);
        if (ok) {
            auto &cfg = AppConfig::instance();
            cfg.transcription.modelId = QStringLiteral("custom:") + QFileInfo(message).fileName();
            cfg.transcription.modelPath = message;
            cfg.save();
            emit modelSelectionChanged();
        }
        refreshModels();
    });
    connect(m_models, &LocalModelManager::removeFinished, this,
            [this](const QString &, bool ok, const QString &message) {
        m_catalogStatus->setText(message);
        if (ok) refreshModels();
    });
    connect(m_models, &LocalModelManager::catalogUpdateFinished, this,
            [this](bool ok, const QString &message) {
        m_catalogStatus->setText(ok ? tr("Model catalog updated.") : message);
        if (ok) loadCatalog();
    });

    loadCatalog();
    refreshRuntimes();
    updateBackendCombo();
    QTimer::singleShot(0, this, [this] {
        const QString modelId = AppConfig::instance().transcription.modelId;
        if (!modelId.isEmpty()) {
            const QString variant = modelId.section(QLatin1Char(':'), 0, 0);
            for (int i = 0; i < m_modelList->count(); ++i) {
                QListWidgetItem *item = m_modelList->item(i);
                if (item->data(Qt::UserRole).toString() == variant) {
                    m_modelList->setCurrentItem(item);
                    break;
                }
            }
        }
    });
}

void ModelManagerPage::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(32, 28, 32, 28);
    root->setSpacing(20);

    auto *title = new QLabel(tr("Models"), this);
    title->setObjectName("pageTitle");
    m_pageTitle = title;
    root->addWidget(title);
    auto *subtitle = new QLabel(tr("One engine for every model. Install the runtime once, then choose the model that fits your language and hardware."), this);
    subtitle->setObjectName("pageSubtitle");
    subtitle->setWordWrap(true);
    m_pageSubtitle = subtitle;
    root->addWidget(subtitle);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(20);
    layout->addWidget(buildRuntimeCard());
    layout->addWidget(buildModelsCard(), 1);
    scroll->setWidget(content);
    root->addWidget(scroll, 1);
}

QWidget *ModelManagerPage::buildRuntimeCard()
{
    auto *card = new QFrame(this);
    card->setObjectName("surfaceCard");
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(22, 20, 22, 20);
    layout->setSpacing(12);

    auto *head = new QHBoxLayout;
    auto *title = new QLabel(tr("transcribe.cpp runtime"), card);
    title->setObjectName("cardTitle");
    m_runtimeTitle = title;
    head->addWidget(title);
    head->addStretch();
    m_runtimeProgress = new QProgressBar(card);
    m_runtimeProgress->setFixedWidth(180);
    m_runtimeProgress->hide();
    head->addWidget(m_runtimeProgress);
    layout->addLayout(head);

    auto *description = new QLabel(tr("Runs Whisper, Parakeet, Qwen3-ASR, Fun-ASR-Nano and other GGUF speech models with automatic GPU acceleration."), card);
    description->setObjectName("secondaryText");
    description->setWordWrap(true);
    m_runtimeDesc = description;
    layout->addWidget(description);

    for (const BackendSpec &spec : BackendCatalog::all()) {
        auto *row = new QFrame(card);
        row->setObjectName("rowCard");
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(14, 12, 14, 12);
        auto *text = new QVBoxLayout;
        auto *name = new QLabel(spec.name, row);
        name->setObjectName("rowTitle");
        auto *detail = new QLabel(spec.description, row);
        detail->setObjectName("secondaryText");
        detail->setWordWrap(true);
        m_runtimeNameLabels.insert(spec.variantId, name);
        m_runtimeDetailLabels.insert(spec.variantId, detail);
        text->addWidget(name);
        text->addWidget(detail);
        rowLayout->addLayout(text, 1);

        auto *status = new QLabel(row);
        status->setObjectName("statusPill");
        m_runtimeStatusLabels.insert(spec.variantId, status);
        rowLayout->addWidget(status);

        auto *button = new QPushButton(row);
        button->setObjectName("secondaryButton");
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumHeight(36);
        connect(button, &QPushButton::clicked, this, [this, variant = spec.variantId] {
            if (BackendCatalog::isInstalled(variant)) {
                if (BackendCatalog::activateVariant(variant)) {
                    updateBackendCombo();
                    m_catalogStatus->setText(tr("Active runtime changed."));
                    emit modelSelectionChanged();
                }
            } else {
                installRuntime(variant);
            }
        });
        m_runtimeButtons.insert(spec.variantId, button);
        rowLayout->addWidget(button);
        layout->addWidget(row);
    }

    auto *backendRow = new QHBoxLayout;
    auto *backendLabel = new QLabel(tr("Compute"), card);
    m_computeLabel = backendLabel;
    m_backendCombo = new QComboBox(card);
    m_backendCombo->addItem(tr("Automatic"), "auto");
#ifdef Q_OS_MACOS
    m_backendCombo->addItem(tr("Apple Metal"), "metal");
    m_backendCombo->addItem(tr("CPU"), "cpu");
#else
    m_backendCombo->addItem(tr("CPU"), "cpu");
    m_backendCombo->addItem(tr("Vulkan GPU"), "vulkan");
    m_backendCombo->addItem(tr("NVIDIA CUDA"), "cuda");
#endif
    m_backendCombo->setToolTip(tr("Automatically pick the best available backend for your hardware"));
    backendRow->addWidget(backendLabel);
    backendRow->addWidget(m_backendCombo);
    backendRow->addStretch();
    m_catalogStatus = new QLabel(card);
    m_catalogStatus->setObjectName("secondaryText");
    backendRow->addWidget(m_catalogStatus);
    layout->addLayout(backendRow);

    connect(m_backendCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (m_loading || index < 0) return;
        AppConfig::instance().transcription.computeDevice = m_backendCombo->itemData(index).toString();
        AppConfig::instance().save();
        emit modelSelectionChanged();
    });
    return card;
}

QWidget *ModelManagerPage::buildModelsCard()
{
    auto *card = new QFrame(this);
    card->setObjectName("surfaceCard");
    card->setMinimumHeight(620);
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(22, 20, 22, 20);
    layout->setSpacing(14);

    auto *head = new QHBoxLayout;
    auto *title = new QLabel(tr("Model library"), card);
    title->setObjectName("cardTitle");
    m_modelsTitle = title;
    head->addWidget(title);
    head->addStretch();
    auto *updateCatalog = new QPushButton(tr("Update catalog"), card);
    updateCatalog->setObjectName("quietButton");
    m_updateCatalogButton = updateCatalog;
    connect(updateCatalog, &QPushButton::clicked, m_models, &LocalModelManager::checkCatalogUpdate);
    head->addWidget(updateCatalog);
    auto *import = new QPushButton(tr("Import GGUF…"), card);
    import->setObjectName("secondaryButton");
    m_importButton = import;
    connect(import, &QPushButton::clicked, this, [this] {
        const QString source = QFileDialog::getOpenFileName(this, tr("Import GGUF model"), {},
            tr("GGUF models (*.gguf);;All files (*.*)"));
        if (!source.isEmpty()) m_models->importGgufAsync(source, AppConfig::instance().paths.modelRoot);
    });
    head->addWidget(import);
    layout->addLayout(head);

    auto *filters = new QHBoxLayout;
    m_search = new QLineEdit(card);
    if (m_search) m_search->setPlaceholderText(tr("Search models…"));
    m_search->setClearButtonEnabled(true);
    filters->addWidget(m_search, 2);
    m_languageFilter = new QComboBox(card);
    m_languageFilter->setMinimumWidth(230);
    m_languageFilter->setMaxVisibleItems(12);
    filters->addWidget(m_languageFilter);
    m_onlyInstalled = new QCheckBox(tr("Installed only"), card);
    filters->addWidget(m_onlyInstalled);
    layout->addLayout(filters);

    auto *body = new QSplitter(Qt::Horizontal, card);
    body->setHandleWidth(12);
    m_modelList = new QListWidget(body);
    m_modelList->setObjectName("modelList");
    if (m_modelList) m_modelList->setToolTip(tr("★ = recommended for most users"));
    m_modelList->setMinimumWidth(300);
    body->addWidget(m_modelList);

    auto *detail = new QFrame(body);
    detail->setObjectName("detailPanel");
    auto *detailLayout = new QVBoxLayout(detail);
    detailLayout->setContentsMargins(20, 18, 20, 18);
    detailLayout->setSpacing(10);
    m_detailTitle = new QLabel(detail);
    m_detailTitle->setObjectName("detailTitle");
    m_detailTitle->setWordWrap(true);
    m_detailMeta = new QLabel(detail);
    m_detailMeta->setObjectName("secondaryText");
    m_detailMeta->setWordWrap(true);
    m_detailDescription = new QLabel(detail);
    m_detailDescription->setWordWrap(true);
    m_detailStatus = new QLabel(detail);
    m_detailStatus->setObjectName("statusPill");
    m_detailStatus->setWordWrap(true);
    m_quantCombo = new QComboBox(detail);
    m_quantCombo->setMaxVisibleItems(8);
    m_downloadProgress = new QProgressBar(detail);
    m_downloadProgress->setRange(0, 100);
    m_downloadProgress->hide();

    auto *actions = new QHBoxLayout;
    m_installButton = new QPushButton(tr("Install"), detail);
    m_installButton->setObjectName("primaryButton");
    m_removeButton = new QPushButton(tr("Remove"), detail);
    m_removeButton->setObjectName("quietButton");
    m_useButton = new QPushButton(tr("Use model"), detail);
    m_useButton->setObjectName("secondaryButton");
    actions->addWidget(m_installButton);
    actions->addWidget(m_useButton);
    actions->addWidget(m_removeButton);
    actions->addStretch();
    detailLayout->addWidget(m_detailTitle);
    detailLayout->addWidget(m_detailMeta);
    detailLayout->addWidget(m_detailStatus);
    detailLayout->addLayout(actions);
    m_quantLabel = new QLabel(tr("Quantization"), detail);
    detailLayout->addWidget(m_quantLabel);
    detailLayout->addWidget(m_quantCombo);
    detailLayout->addWidget(m_downloadProgress);
    detailLayout->addWidget(m_detailDescription);
    detailLayout->addStretch();
    body->addWidget(detail);
    body->setStretchFactor(0, 2);
    body->setStretchFactor(1, 3);
    layout->addWidget(body, 1);

    connect(m_search, &QLineEdit::textChanged, this, [this] { refreshModels(); });
    connect(m_languageFilter, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { refreshModels(); });
    connect(m_onlyInstalled, &QCheckBox::toggled, this, [this] { refreshModels(); });
    connect(m_modelList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        if (!item) return;
        m_selectedVariant = item->data(Qt::UserRole).toString();
        m_selectedCustomPath = item->data(Qt::UserRole + 1).toString();
        showModel(m_selectedVariant, m_selectedCustomPath);
    });
    connect(m_quantCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
        if (!m_loading) updateModelActions();
    });
    connect(m_installButton, &QPushButton::clicked, this, [this] {
        if (m_models->isDownloading()) m_models->cancel();
        else installSelectedModel();
    });
    connect(m_removeButton, &QPushButton::clicked, this, &ModelManagerPage::removeSelectedModel);
    connect(m_useButton, &QPushButton::clicked, this, &ModelManagerPage::activateSelectedModel);
    return card;
}

void ModelManagerPage::loadCatalog()
{
    QString error;
    m_catalog = ModelCatalog::models(&error);
    if (!error.isEmpty() && m_catalogStatus) m_catalogStatus->setText(error);
    std::stable_sort(m_catalog.begin(), m_catalog.end(), [](const CatalogModel &a, const CatalogModel &b) {
        const auto rank = [](const CatalogModel &model) {
            if (model.variant == QLatin1String("whisper-large-v3-turbo")) return 0;
            if (model.variant == QLatin1String("fun-asr-mlt-nano-2512")) return 1;
            if (model.variant == QLatin1String("qwen3-asr-1.7b")) return 2;
            return 3;
        };
        const int ra = rank(a);
        const int rb = rank(b);
        return ra == rb ? a.displayName.compare(b.displayName, Qt::CaseInsensitive) < 0 : ra < rb;
    });
    const QString current = m_languageFilter ? m_languageFilter->currentData().toString() : QStringLiteral("all");
    if (m_languageFilter) {
        const QSignalBlocker blocker(m_languageFilter);
        m_languageFilter->clear();
        m_languageFilter->addItem(tr("All languages"), "all");
        QStringList languages;
        for (const CatalogModel &model : m_catalog) languages << model.languages;
        languages.removeDuplicates();
        languages.sort();
        for (const QString &code : languages)
            m_languageFilter->addItem(ModelCatalog::languageDisplayName(code), code);
        const int index = m_languageFilter->findData(current);
        m_languageFilter->setCurrentIndex(index >= 0 ? index : 0);
    }
    refreshModels();
}

void ModelManagerPage::refreshModels()
{
    if (!m_modelList) return;
    const QString previousVariant = m_selectedVariant;
    const QString previousCustom = m_selectedCustomPath;
    m_loading = true;
    m_modelList->clear();
    const QString query = m_search->text().trimmed();
    const QString language = m_languageFilter->currentData().toString();
    const bool installedOnly = m_onlyInstalled->isChecked();

    for (const CatalogModel &model : m_catalog) {
        if (!query.isEmpty()
            && !model.displayName.contains(query, Qt::CaseInsensitive)
            && !model.variant.contains(query, Qt::CaseInsensitive)) continue;
        if (language != QLatin1String("all") && !model.languages.contains(language)) continue;

        bool installed = false;
        QString installedQuant;
        for (const CatalogQuant &quant : model.quants) {
            if (LocalModelManager::isInstalled(model, quant.name, AppConfig::instance().paths.modelRoot)) {
                installed = true;
                installedQuant = quant.name;
                break;
            }
        }
        if (installedOnly && !installed) continue;

        const bool recommended = model.variant == QLatin1String("whisper-large-v3-turbo")
            || model.variant == QLatin1String("fun-asr-mlt-nano-2512")
            || model.variant == QLatin1String("qwen3-asr-1.7b");
        auto *item = new QListWidgetItem(
            QStringLiteral("%1%2  ·  %3")
                .arg(recommended ? QStringLiteral("★ ") : QString(), model.displayName,
                     installed ? tr("Installed %1").arg(installedQuant) : tr("Not installed")),
            m_modelList);
        item->setData(Qt::UserRole, model.variant);
        item->setData(Qt::UserRole + 1, QString());
        item->setData(Qt::UserRole + 2, model.displayName);
        if (model.variant == previousVariant && previousCustom.isEmpty())
            m_modelList->setCurrentItem(item);
        if (model.variant == AppConfig::instance().transcription.modelId.section(QLatin1Char(':'), 0, 0)
            && previousVariant.isEmpty()) m_modelList->setCurrentItem(item);
    }

    const QString customDir = QDir(AppConfig::instance().paths.modelRoot.isEmpty()
        ? LocalModelManager::defaultRoot() : AppConfig::instance().paths.modelRoot)
        .filePath(QStringLiteral("custom"));
    for (const QFileInfo &file : QDir(customDir).entryInfoList({QStringLiteral("*.gguf")}, QDir::Files)) {
        if (!query.isEmpty() && !file.fileName().contains(query, Qt::CaseInsensitive)) continue;
        auto *item = new QListWidgetItem(tr("%1 · Custom").arg(file.fileName()), m_modelList);
        item->setData(Qt::UserRole, QStringLiteral("custom"));
        item->setData(Qt::UserRole + 1, file.absoluteFilePath());
        item->setData(Qt::UserRole + 2, file.fileName());
        if (file.absoluteFilePath() == previousCustom
            || (previousCustom.isEmpty()
                && AppConfig::instance().transcription.modelPath
                       == file.absoluteFilePath()))
            m_modelList->setCurrentItem(item);
    }
    m_loading = false;
    if (m_modelList->count() == 0) {
        m_detailTitle->setText(tr("No models match these filters."));
        m_detailMeta->clear();
        m_detailDescription->clear();
        m_detailStatus->clear();
        m_quantCombo->clear();
        updateModelActions();
    } else if (!m_modelList->currentItem()) {
        m_modelList->setCurrentRow(0);
    }
}

void ModelManagerPage::showModel(const QString &variant, const QString &customPath)
{
    m_loading = true;
    m_quantCombo->clear();
    if (!customPath.isEmpty()) {
        const QFileInfo file(customPath);
        m_detailTitle->setText(file.fileName());
        m_detailMeta->setText(tr("Custom GGUF · %1 · cue timing estimated from speech regions")
            .arg(sizeLabel(file.size())));
        m_detailDescription->setText(tr("This file is used directly by transcribe.cpp. Its model family and language support are detected by the runtime."));
        m_detailStatus->setText(file.exists() ? tr("Installed") : tr("File missing"));
        m_loading = false;
        updateModelActions();
        return;
    }

    const CatalogModel model = ModelCatalog::find(variant);
    if (model.variant.isEmpty()) {
        m_loading = false;
        return;
    }
    const QString activeQuant = activeQuantFor(model, AppConfig::instance().transcription.modelId);
    for (const CatalogQuant &quant : model.quants) {
        QString label = quant.name;
        if (!quant.filename.isEmpty()) label += QStringLiteral("  ·  ") + sizeLabel(quant.size);
        if (!LocalModelManager::isInstalled(model, quant.name, AppConfig::instance().paths.modelRoot))
            label += QStringLiteral("  ·  ") + tr("Not installed");
        if (quant.errPct >= 0) label += tr("  ·  %1% error (WER/CER)").arg(quant.errPct);
        m_quantCombo->addItem(label, quant.name);
    }
    const int quantIndex = m_quantCombo->findData(activeQuant);
    if (quantIndex >= 0) m_quantCombo->setCurrentIndex(quantIndex);

    QStringList languageNames;
    for (const QString &code : model.languages.mid(0, 10))
        languageNames << ModelCatalog::languageDisplayName(code);
    if (model.languages.size() > 10) languageNames << tr("+%1 more").arg(model.languages.size() - 10);
    m_detailTitle->setText(model.displayName);
    m_detailMeta->setText(tr("%1 · %2 languages\n%3")
        .arg(model.family, QString::number(model.languages.size()), languageNames.join(QStringLiteral(", "))));
    m_detailDescription->setText(model.supportsTimestamps
        ? tr("Native segment timestamps. Long media is decoded directly by the model.")
        : tr("This model does not expose timestamps. Yumu detects speech regions and maps each cue back to the original media time."));
    m_loading = false;
    updateModelActions();
}

void ModelManagerPage::updateModelActions()
{
    if (!m_installButton) return;
    const bool custom = !m_selectedCustomPath.isEmpty();
    const CatalogModel model = custom ? CatalogModel{} : ModelCatalog::find(m_selectedVariant);
    const QString quant = m_quantCombo->currentData().toString();
    QString path;
    const bool installed = custom ? QFileInfo::exists(m_selectedCustomPath)
        : (!model.variant.isEmpty()
           && LocalModelManager::isInstalled(model, quant, AppConfig::instance().paths.modelRoot, &path));
    const bool downloading = m_models->isDownloading();

    m_installButton->setVisible(!custom);
    m_installButton->setEnabled(!model.variant.isEmpty() || downloading);
    m_installButton->setText(downloading ? tr("Cancel download") : tr("Install selected"));
    m_removeButton->setVisible(installed);
    m_removeButton->setEnabled(installed);
    m_useButton->setVisible(installed);
    m_useButton->setEnabled(installed);
    m_quantCombo->setEnabled(!custom && !downloading);

    if (custom) {
        m_detailStatus->setText(installed ? tr("Custom model ready.") : tr("Custom file is missing."));
    } else if (model.variant.isEmpty()) {
        m_detailStatus->setText(tr("Select a model to see its details."));
    } else if (downloading) {
        m_detailStatus->setText(tr("Downloading model…"));
    } else if (installed) {
        m_detailStatus->setText(tr("Installed at %1").arg(QDir::toNativeSeparators(path)));
    } else {
        m_detailStatus->setText(tr("Not installed. SHA-256 is resolved before download."));
    }
}

void ModelManagerPage::installSelectedModel()
{
    const CatalogModel model = ModelCatalog::find(m_selectedVariant);
    if (model.variant.isEmpty()) return;
    m_models->download(model, m_quantCombo->currentData().toString(),
                       AppConfig::instance().paths.modelRoot);
    updateModelActions();
}

void ModelManagerPage::removeSelectedModel()
{
    QString path = m_selectedCustomPath;
    if (path.isEmpty()) {
        const CatalogModel model = ModelCatalog::find(m_selectedVariant);
        LocalModelManager::isInstalled(model, m_quantCombo->currentData().toString(),
                                       AppConfig::instance().paths.modelRoot, &path);
    }
    if (!path.isEmpty()) m_models->removeAsync(path);
}

void ModelManagerPage::activateSelectedModel()
{
    auto &cfg = AppConfig::instance();
    if (!m_selectedCustomPath.isEmpty()) {
        cfg.transcription.modelId = QStringLiteral("custom:") + QFileInfo(m_selectedCustomPath).fileName();
        cfg.transcription.modelPath = m_selectedCustomPath;
    } else {
        const CatalogModel model = ModelCatalog::find(m_selectedVariant);
        const QString quant = m_quantCombo->currentData().toString();
        QString path;
        if (!LocalModelManager::isInstalled(model, quant, cfg.paths.modelRoot, &path)) return;
        cfg.transcription.modelId = model.variant + QLatin1Char(':') + quant;
        cfg.transcription.modelPath = path;
    }
    cfg.save();
    m_catalogStatus->setText(tr("Active transcription model changed."));
    emit modelSelectionChanged();
}

void ModelManagerPage::installRuntime(const QString &variant)
{
    if (m_installer->isBusy()) return;
    m_catalogStatus->setText(BackendCatalog::variantLabel(variant));
    m_installer->install(variant);
}

void ModelManagerPage::refreshRuntimes()
{
    for (const BackendSpec &spec : BackendCatalog::all()) {
        const bool installed = BackendCatalog::isInstalled(spec.variantId);
        QLabel *status = m_runtimeStatusLabels.value(spec.variantId, nullptr);
        QPushButton *button = m_runtimeButtons.value(spec.variantId);
        if (status) status->setText(installed ? tr("Installed") : tr("Not installed"));
        if (button) {
            button->setText(installed ? tr("Use runtime") : tr("Install"));
            button->setEnabled(!m_installer->isBusy() || m_installer->isBusy(spec.variantId));
        }
    }
}

void ModelManagerPage::updateBackendCombo()
{
    if (!m_backendCombo) return;
    m_loading = true;
    const int index = m_backendCombo->findData(AppConfig::instance().transcription.computeDevice);
    m_backendCombo->setCurrentIndex(index >= 0 ? index : 0);
    m_loading = false;
}

void ModelManagerPage::retranslateUi()
{
    if (m_pageTitle) m_pageTitle->setText(tr("Models"));
    if (m_pageSubtitle) m_pageSubtitle->setText(tr("One engine for every model. Install the runtime once, then choose the model that fits your language and hardware."));
    if (m_runtimeTitle) m_runtimeTitle->setText(tr("transcribe.cpp runtime"));
    if (m_runtimeDesc) m_runtimeDesc->setText(tr("Runs Whisper, Parakeet, Qwen3-ASR, Fun-ASR-Nano and other GGUF speech models with automatic GPU acceleration."));
    for (const BackendSpec &spec : BackendCatalog::all()) {
        if (auto *label = m_runtimeNameLabels.value(spec.variantId, nullptr)) label->setText(spec.name);
        if (auto *label = m_runtimeDetailLabels.value(spec.variantId, nullptr)) label->setText(spec.description);
    }
    if (m_computeLabel) m_computeLabel->setText(tr("Compute"));
    if (m_backendCombo) {
        const QSignalBlocker blocker(m_backendCombo);
        m_backendCombo->setItemText(0, tr("Automatic"));
#ifdef Q_OS_MACOS
        m_backendCombo->setItemText(1, tr("Apple Metal"));
        m_backendCombo->setItemText(2, tr("CPU"));
#else
        m_backendCombo->setItemText(1, tr("CPU"));
        m_backendCombo->setItemText(2, tr("Vulkan GPU"));
        m_backendCombo->setItemText(3, tr("NVIDIA CUDA"));
#endif
        m_backendCombo->setToolTip(tr("Automatically pick the best available backend for your hardware"));
    }
    if (m_modelsTitle) m_modelsTitle->setText(tr("Model library"));
    if (m_updateCatalogButton) m_updateCatalogButton->setText(tr("Update catalog"));
    if (m_importButton) m_importButton->setText(tr("Import GGUF…"));
    if (m_search) m_search->setPlaceholderText(tr("Search models…"));
    if (m_onlyInstalled) m_onlyInstalled->setText(tr("Installed only"));
    if (m_quantLabel) m_quantLabel->setText(tr("Quantization"));
    if (m_modelList) m_modelList->setToolTip(tr("★ = recommended for most users"));
    loadCatalog();
    refreshRuntimes();
    updateModelActions();
}
