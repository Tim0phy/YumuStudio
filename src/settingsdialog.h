#pragma once
#include <QDialog>
#include <QVector>

#include "appconfig.h"

class QCheckBox;
class QComboBox;
class QFrame;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QVBoxLayout;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    enum PageIndex {
        GeneralPageIndex = 0,
        TranscriptionPageIndex,
        TranslationPageIndex,
        StorageNetworkPageIndex,
        AboutPageIndex
    };

    explicit SettingsDialog(QWidget *parent = nullptr);

    AppPaths paths() const;
    TranscriptionSettings transcriptionSettings() const;
    TranslationParams translationParams() const;
    CorrectionParams correctionParams() const;

    void showPage(int index);
    int currentPage() const;
    void setUpdateCheckStatus(const QString &text, bool checking = false);

public slots:
    void done(int r) override;

protected:
    void keyPressEvent(QKeyEvent *event) override;

signals:
    void languageChanged();
    void appearanceChanged();
    void previewConfigChanged();
    void checkForUpdatesRequested();

private:
    void buildUi();
    QWidget *buildGeneralPage();
    QWidget *buildTranscriptionPage();
    QWidget *buildTranslationPage();
    QWidget *buildStorageNetworkPage();
    QWidget *buildAboutPage();
    QFrame *makeCard(const QString &title, const QString &description, QVBoxLayout **body);
    void loadFromConfig();
    void saveAndAccept();

    QStackedWidget *m_pages = nullptr;
    QVector<QPushButton *> m_navButtons;

    QComboBox *m_uiLanguage = nullptr;
    QComboBox *m_theme = nullptr;
    QCheckBox *m_checkUpdates = nullptr;
    QCheckBox *m_checkAppUpdates = nullptr;
    QPushButton *m_checkUpdatesNowBtn = nullptr;
    QLabel *m_updateStatusLabel = nullptr;
    QCheckBox *m_preventSleep = nullptr;
    QCheckBox *m_learnMistakes = nullptr;
    QSpinBox *m_mistakeThreshold = nullptr;

    QComboBox *m_previewDecodeDevice = nullptr;

    QSpinBox *m_threads = nullptr;
    QCheckBox *m_translate = nullptr;
    QCheckBox *m_useGlossary = nullptr;
    QLineEdit *m_cliPath = nullptr;
    QLineEdit *m_modelRoot = nullptr;
    QLineEdit *m_engineRoot = nullptr;

    QComboBox *m_translationBackend = nullptr;
    QLineEdit *m_translationApiKey = nullptr;
    QLineEdit *m_targetLanguage = nullptr;
    QLineEdit *m_ollamaUrl = nullptr;
    QLineEdit *m_ollamaModel = nullptr;
    QComboBox *m_geminiModel = nullptr;

    QComboBox *m_correctionBackend = nullptr;
    QLineEdit *m_correctionApiKey = nullptr;
    QLineEdit *m_correctionOllamaUrl = nullptr;
    QLineEdit *m_correctionOllamaModel = nullptr;
    QComboBox *m_correctionGeminiModel = nullptr;
    QSpinBox *m_correctionBatchSize = nullptr;
    QLineEdit *m_correctionInstruction = nullptr;

    QCheckBox *m_customTemp = nullptr;
    QLineEdit *m_tempPath = nullptr;
    QLineEdit *m_ffmpegPath = nullptr;
    QComboBox *m_proxyMode = nullptr;
    QLineEdit *m_proxyHost = nullptr;
    QSpinBox *m_proxyPort = nullptr;
};
