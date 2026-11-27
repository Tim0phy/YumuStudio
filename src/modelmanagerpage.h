#pragma once

#include <QHash>
#include <QWidget>

#include "modelcatalog.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QProgressBar;
class QPushButton;
class BackendInstaller;
class LocalModelManager;

class ModelManagerPage : public QWidget {
    Q_OBJECT
public:
    explicit ModelManagerPage(QWidget *parent = nullptr);
    void retranslateUi();

signals:
    void modelSelectionChanged();

private:
    void buildUi();
    QWidget *buildRuntimeCard();
    QWidget *buildModelsCard();
    void loadCatalog();
    void refreshModels();
    void refreshRuntimes();
    void showModel(const QString &variant, const QString &customPath);
    void updateModelActions();
    void installSelectedModel();
    void removeSelectedModel();
    void activateSelectedModel();
    void installRuntime(const QString &variant);
    void updateBackendCombo();

    QList<CatalogModel> m_catalog;
    QLabel *m_pageTitle = nullptr;
    QLabel *m_pageSubtitle = nullptr;
    QLabel *m_runtimeTitle = nullptr;
    QLabel *m_runtimeDesc = nullptr;
    QLabel *m_computeLabel = nullptr;
    QLabel *m_modelsTitle = nullptr;
    QLabel *m_quantLabel = nullptr;
    QHash<QString, QLabel *> m_runtimeNameLabels;
    QHash<QString, QLabel *> m_runtimeDetailLabels;
    QPushButton *m_updateCatalogButton = nullptr;
    QPushButton *m_importButton = nullptr;
    QListWidget *m_modelList = nullptr;
    QLineEdit *m_search = nullptr;
    QComboBox *m_languageFilter = nullptr;
    QComboBox *m_backendCombo = nullptr;
    QCheckBox *m_onlyInstalled = nullptr;
    QLabel *m_catalogStatus = nullptr;
    QLabel *m_detailTitle = nullptr;
    QLabel *m_detailMeta = nullptr;
    QLabel *m_detailDescription = nullptr;
    QLabel *m_detailStatus = nullptr;
    QComboBox *m_quantCombo = nullptr;
    QPushButton *m_installButton = nullptr;
    QPushButton *m_removeButton = nullptr;
    QPushButton *m_useButton = nullptr;
    QProgressBar *m_downloadProgress = nullptr;
    QLabel *m_runtimeStatusStandard = nullptr;
    QLabel *m_runtimeStatusCuda = nullptr;
    QProgressBar *m_runtimeProgress = nullptr;
    QHash<QString, QPushButton *> m_runtimeButtons;
    QString m_selectedVariant;
    QString m_selectedCustomPath;
    BackendInstaller *m_installer = nullptr;
    LocalModelManager *m_models = nullptr;
    bool m_loading = false;
};
