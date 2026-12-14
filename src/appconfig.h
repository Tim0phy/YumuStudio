#pragma once
#include <QString>
#include <QSettings>
#include "translationengine.h"
#include "subtitlecorrectionengine.h"

struct AppPaths {
    QString ffmpegPath;
    QString transcribeCliPath;
    QString modelRoot;
    QString engineRoot;
};

struct TranscriptionSettings {
    QString modelId;
    QString modelPath;
    QString language = QStringLiteral("auto");
    QString computeDevice = QStringLiteral("auto");
    int threads = 0;
    bool translate = false;
    bool useGlossary = true;
    QString customPrompt;
};

struct PreviewParams {
    // Preview always plays at the source resolution and frame rate.
    // Decode device: false = CPU (software), true = GPU (hardware, QT_FFMPEG_DECODING_HW_DEVICE_TYPES=d3d11va...)
    bool hardwarePreview = false;   // GPU 解碼：false=CPU 軟解，true=GPU 硬解
    float volume = 1.0f;            // 預覽音量 (0.0 - 1.0)
    bool muted = false;             // 預覽靜音
};

struct SystemParams {
    QString language = "zh";
    QString theme = "light";   // "dark" | "light"
    bool checkUpdates = true;
    bool preventSleep = true;
    bool useCustomTemp = false;
    QString tempPath;
    int proxyMode = 0;
    QString proxyHost;
    int proxyPort = 0;
    // First-run onboarding: the Engine Center is opened automatically only
    // once so later launches never interrupt the user with a settings page.
    bool onboardingDone = false;
    bool learnMistakes = true;       // auto-learn frequent corrections
    int  mistakeThreshold = 3;       // auto-promote to glossary after N observations
};

struct AppUpdateParams {
    bool    enabled   = true;
    QString repoOwner = "Tim0phy";
    QString repoName  = "YumuStudio";
    QString skippedVersion; // user chose "Skip this version"; don't prompt again until a newer release
};

struct WorkspaceParams {
    QList<int> topSplitSizes;   // video card | right column widths
};

class AppConfig {
public:
    static AppConfig &instance();
    static bool isPortableMode();
    static QString portableRoot();
    void load();
    void save();
    void applyNetworkSettings() const;
    QSettings *settings();

    AppPaths          paths;
    SystemParams      system;
    WorkspaceParams   workspace;
    PreviewParams     preview;
    TranscriptionSettings transcription;
    TranslationParams translation;
    CorrectionParams  correction;
    AppUpdateParams   update;

private:
    AppConfig() = default;
    QSettings *m_settings = nullptr;
    bool m_translationSecretLoadFailed = false;
    QString m_translationStoredSecret;
    bool m_correctionSecretLoadFailed = false;
    QString m_correctionStoredSecret;
};
