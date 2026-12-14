#include "appconfig.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QNetworkProxy>
#include "hardwareprobe.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#pragma comment(lib, "Crypt32.lib")
#elif defined(Q_OS_MACOS)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

namespace {
#ifdef Q_OS_MACOS
CFStringRef toCFString(const QString &s) {
    const QByteArray utf8 = s.toUtf8();
    return CFStringCreateWithBytes(kCFAllocatorDefault,
                                   reinterpret_cast<const UInt8 *>(utf8.constData()),
                                   utf8.size(), kCFStringEncodingUTF8, false);
}

CFMutableDictionaryRef makeKeychainQuery(const QString &accountKey) {
    CFMutableDictionaryRef query = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFStringRef service = CFSTR("com.yumustudio.YumuStudio");
    CFStringRef account = toCFString(accountKey);
    CFDictionarySetValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(query, kSecAttrService, service);
    CFDictionarySetValue(query, kSecAttrAccount, account);
    CFRelease(account);
    return query;
}
#endif

QString protectSecret(const QString &value, const QString &accountKey) {
#ifdef Q_OS_WIN
    Q_UNUSED(accountKey);
    if (value.isEmpty()) return value;
    const QByteArray plain = value.toUtf8();
    DATA_BLOB input{static_cast<DWORD>(plain.size()),
                    reinterpret_cast<BYTE *>(const_cast<char *>(plain.constData()))};
    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"Yumu Studio", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        qWarning("DPAPI encryption failed; secret will not be persisted.");
        return {};
    }
    const QByteArray encrypted(reinterpret_cast<const char *>(output.pbData),
                               static_cast<int>(output.cbData));
    LocalFree(output.pbData);
    return QStringLiteral("dpapi:") + QString::fromLatin1(encrypted.toBase64());
#elif defined(Q_OS_MACOS)
    CFMutableDictionaryRef query = makeKeychainQuery(accountKey);
    if (value.isEmpty()) {
        SecItemDelete(query);
        CFRelease(query);
        return {};
    }
    const QByteArray plain = value.toUtf8();
    CFDataRef data = CFDataCreate(kCFAllocatorDefault,
                                  reinterpret_cast<const UInt8 *>(plain.constData()),
                                  plain.size());
    CFMutableDictionaryRef attrs = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(attrs, kSecValueData, data);
    OSStatus status = SecItemUpdate(query, attrs);
    if (status == errSecItemNotFound) {
        CFDictionarySetValue(query, kSecValueData, data);
        status = SecItemAdd(query, nullptr);
    }
    CFRelease(attrs);
    CFRelease(data);
    CFRelease(query);
    if (status != errSecSuccess) {
        qWarning("macOS Keychain write failed (OSStatus %d); secret will not be persisted.", int(status));
        return {};
    }
    return QStringLiteral("keychain:") + accountKey;
#else
    Q_UNUSED(accountKey);
    return value;
#endif
}

QString normalizeComputeDevice(const QString &device) {
    const QString lower = device.trimmed().toLower();
#ifdef Q_OS_MACOS
    if (lower == QLatin1String("auto") || lower == QLatin1String("metal")
        || lower == QLatin1String("cpu")) {
        return lower;
    }
    return QStringLiteral("auto");
#else
    if (lower == QLatin1String("auto") || lower == QLatin1String("cpu")
        || lower == QLatin1String("vulkan") || lower == QLatin1String("cuda")) {
        return lower;
    }
    return QStringLiteral("auto");
#endif
}

QString unprotectSecret(const QString &value, const QString &accountKey, bool *ok = nullptr) {
    if (ok) *ok = true;
#ifdef Q_OS_WIN
    Q_UNUSED(accountKey);
    if (!value.startsWith(QStringLiteral("dpapi:"))) return value;
    const QByteArray encrypted = QByteArray::fromBase64(value.mid(6).toLatin1());
    DATA_BLOB input{static_cast<DWORD>(encrypted.size()),
                    reinterpret_cast<BYTE *>(const_cast<char *>(encrypted.constData()))};
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        if (ok) *ok = false;
        qWarning("DPAPI decryption failed; existing encrypted secret will be preserved unless overwritten.");
        return {};
    }
    const QString plain = QString::fromUtf8(reinterpret_cast<const char *>(output.pbData),
                                             static_cast<int>(output.cbData));
    LocalFree(output.pbData);
    return plain;
#elif defined(Q_OS_MACOS)
    if (!value.startsWith(QStringLiteral("keychain:"))) return value;
    const QString storedKey = value.mid(9);
    CFMutableDictionaryRef query = makeKeychainQuery(storedKey.isEmpty() ? accountKey : storedKey);
    CFDictionarySetValue(query, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(query, kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef result = nullptr;
    const OSStatus status = SecItemCopyMatching(query, &result);
    CFRelease(query);
    if (status != errSecSuccess || !result) {
        if (status != errSecItemNotFound) {
            if (ok) *ok = false;
            qWarning("macOS Keychain read failed (OSStatus %d).", int(status));
        }
        if (result) CFRelease(result);
        return {};
    }
    QString plain;
    if (CFGetTypeID(result) == CFDataGetTypeID()) {
        const CFDataRef data = static_cast<CFDataRef>(result);
        plain = QString::fromUtf8(reinterpret_cast<const char *>(CFDataGetBytePtr(data)),
                                  static_cast<int>(CFDataGetLength(data)));
    } else {
        if (ok) *ok = false;
    }
    CFRelease(result);
    return plain;
#else
    Q_UNUSED(accountKey);
    return value;
#endif
}
}

AppConfig &AppConfig::instance() {
    static AppConfig inst;
    return inst;
}

bool AppConfig::isPortableMode() {
    const QString root = QCoreApplication::applicationDirPath();
    return QFileInfo::exists(QDir(root).filePath("portable.flag"))
        || QFileInfo::exists(QDir(root).filePath("portable.ini"));
}

QString AppConfig::portableRoot() {
    return QCoreApplication::applicationDirPath();
}

QSettings *AppConfig::settings() {
    if (!m_settings) {
        QString dir = isPortableMode()
            ? QDir(portableRoot()).filePath("config")
            : QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QDir().mkpath(dir);
        m_settings = new QSettings(dir + "/settings.ini", QSettings::IniFormat);
    }
    return m_settings;
}

void AppConfig::load() {
    auto *s = settings();

    s->beginGroup("System");
    system.language      = s->value("language", "zh").toString();
    system.theme         = s->value("theme", "light").toString();
    system.checkUpdates  = s->value("checkUpdates", true).toBool();
    system.preventSleep  = s->value("preventSleep", true).toBool();
    system.useCustomTemp = s->value("useCustomTemp", false).toBool();
    system.tempPath      = s->value("tempPath", QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("yumu_studio")).toString();
    system.proxyMode     = s->value("proxyMode", 0).toInt();
    system.proxyHost     = s->value("proxyHost", "").toString();
    system.proxyPort     = s->value("proxyPort", 0).toInt();
    system.onboardingDone = s->value("onboardingDone", false).toBool();
    system.learnMistakes  = s->value("learnMistakes", true).toBool();
    system.mistakeThreshold = s->value("mistakeThreshold", 3).toInt();
    s->endGroup();

    s->beginGroup("Paths");
    const QString portableBin = QDir(portableRoot()).filePath("bin");
    const QString configuredFfmpeg = s->value("ffmpeg", "").toString();
    const QString configuredCli = s->value("transcribeCli", "").toString();
#ifdef Q_OS_WIN
    const QString portableFfmpeg = QDir(portableBin).filePath("ffmpeg.exe");
    const QString portableCli = QDir(portableBin).filePath("yumu-transcribe.exe");
    paths.ffmpegPath = QFileInfo::exists(portableFfmpeg) ? portableFfmpeg
        : (configuredFfmpeg.isEmpty() ? QStringLiteral("ffmpeg") : configuredFfmpeg);
    paths.transcribeCliPath = QFileInfo::exists(portableCli) ? portableCli : configuredCli;
#else
    QString resolvedFfmpeg;
    for (const QString &cand : {QDir(portableRoot()).filePath("ffmpeg"),
                                QDir(portableBin).filePath("ffmpeg")}) {
        if (QFileInfo::exists(cand)) { resolvedFfmpeg = cand; break; }
    }
    if (resolvedFfmpeg.isEmpty()) {
        if (!configuredFfmpeg.isEmpty()) {
            resolvedFfmpeg = configuredFfmpeg;
        } else {
#ifdef Q_OS_MACOS
            for (const QString &brewCand : {QStringLiteral("/opt/homebrew/bin/ffmpeg"),
                                            QStringLiteral("/usr/local/bin/ffmpeg")}) {
                if (QFileInfo::exists(brewCand)) { resolvedFfmpeg = brewCand; break; }
            }
#endif
            if (resolvedFfmpeg.isEmpty()) resolvedFfmpeg = QStringLiteral("ffmpeg");
        }
    }
    paths.ffmpegPath = resolvedFfmpeg;

    QString resolvedCli;
    for (const QString &cand : {QDir(portableRoot()).filePath("yumu-transcribe"),
                                QDir(portableBin).filePath("yumu-transcribe")}) {
        if (QFileInfo::exists(cand)) { resolvedCli = cand; break; }
    }
    paths.transcribeCliPath = resolvedCli.isEmpty() ? configuredCli : resolvedCli;
#endif
    paths.modelRoot = s->value("modelRoot", isPortableMode()
        ? QDir(portableRoot()).filePath("models") : QString()).toString();
    paths.engineRoot = s->value("engineRoot", "").toString();
    s->endGroup();

    s->beginGroup("Whisper");
    const QString legacyModelId = s->value("modelId", QString()).toString();
    const QString legacyLanguage = s->value("language", QStringLiteral("auto")).toString();
    const QString legacyDevice = s->value("computeDevice", QStringLiteral("auto")).toString();
    const int legacyThreads = s->value("threads", 0).toInt();
    const bool legacyTranslate = s->value("translate", false).toBool();
    const bool legacyUseGlossary = s->value("useGlossary", true).toBool();
    const QString legacyPrompt = s->value("customPrompt", QString()).toString();
    s->endGroup();

    QString legacyModelPath;
    s->beginGroup("Paths");
    legacyModelPath = s->value("model", QString()).toString();
    s->endGroup();
    if (legacyModelPath.isEmpty()) {
        s->beginGroup("Whisper");
        legacyModelPath = s->value("modelPath", QString()).toString();
        s->endGroup();
    }

    s->beginGroup("Transcription");
    transcription.modelId = s->value("modelId", legacyModelId).toString();
    transcription.modelPath = s->value("modelPath", legacyModelPath).toString();
    transcription.language = s->value("language", legacyLanguage).toString();
    transcription.computeDevice = s->value("computeDevice", legacyDevice).toString();
    transcription.threads = s->value("threads", legacyThreads).toInt();
    transcription.translate = s->value("translate", legacyTranslate).toBool();
    transcription.useGlossary = s->value("useGlossary", legacyUseGlossary).toBool();
    transcription.customPrompt = s->value("customPrompt", legacyPrompt).toString();
    transcription.computeDevice = normalizeComputeDevice(transcription.computeDevice);
    s->endGroup();

    s->beginGroup("Workspace");
    workspace.topSplitSizes.clear();
    for (const QVariant &v : s->value("topSplitSizes").toList())
        workspace.topSplitSizes << v.toInt();
    s->endGroup();

    s->beginGroup("Preview");
    // Drop legacy low-res / fps-cap keys; preview now always uses the source
    // resolution and frame rate.
    s->remove("lowResPreview");
    s->remove("previewWidth");
    s->remove("previewFpsCap");
    if (s->contains("hardwarePreview")) {
        preview.hardwarePreview = s->value("hardwarePreview").toBool();
    } else {
#ifdef Q_OS_MACOS
        const bool hasGpu = HardwareProbe::hasMetalGpuQuick();
        preview.hardwarePreview = hasGpu;
        qDebug("[AppConfig] first run hardwarePreview auto=%d (macOS Metal/VideoToolbox)", hasGpu);
#else
        // 首次啟動：若快速檢測到 GPU (NVIDIA 或 Vulkan 運行庫) 則自動選 GPU 解碼
        const bool hasNvidia = HardwareProbe::hasNvidiaGpuQuick();
        const bool hasVulkan = HardwareProbe::vulkanRuntimeQuick();
        const bool hasGpu = hasNvidia || hasVulkan;
        preview.hardwarePreview = hasGpu;
        qDebug("[AppConfig] first run hardwarePreview auto=%d hasNvidia=%d vulkan=%d",
               hasGpu, hasNvidia, hasVulkan);
#endif
        s->setValue("hardwarePreview", preview.hardwarePreview);
        s->sync();
    }
    preview.volume = qBound(0.0f, s->value("volume", 1.0f).toFloat(), 1.0f);
    preview.muted  = s->value("muted", false).toBool();
    s->endGroup();

    s->beginGroup("Translation");
    translation.backend     = static_cast<TranslationBackend>(s->value("backend", 0).toInt());
    const QString storedApiKey = s->value("apiKey", "").toString();
    bool translationSecretOk = true;
    translation.apiKey      = unprotectSecret(storedApiKey, QStringLiteral("translation.apiKey"), &translationSecretOk);
    m_translationSecretLoadFailed = !translationSecretOk;
    m_translationStoredSecret = translationSecretOk ? QString() : storedApiKey;
    translation.targetLang  = s->value("targetLang",  "zh-TW").toString();
    translation.ollamaUrl   = s->value("ollamaUrl",   "http://localhost:11434").toString();
    translation.ollamaModel = s->value("ollamaModel", "llama3").toString();
    translation.geminiModel = s->value("geminiModel", "gemini-2.0-flash").toString();
    s->endGroup();

    s->beginGroup("Correction");
    correction.backend     = static_cast<CorrectionBackend>(s->value("backend", static_cast<int>(CorrectionBackend::OpenAI)).toInt());
    const QString storedCorrApiKey = s->value("apiKey", "").toString();
    bool correctionSecretOk = true;
    correction.apiKey      = unprotectSecret(storedCorrApiKey, QStringLiteral("correction.apiKey"), &correctionSecretOk);
    m_correctionSecretLoadFailed = !correctionSecretOk;
    m_correctionStoredSecret = correctionSecretOk ? QString() : storedCorrApiKey;
    correction.ollamaUrl   = s->value("ollamaUrl",   "http://localhost:11434").toString();
    correction.ollamaModel = s->value("ollamaModel", "llama3").toString();
    correction.geminiModel = s->value("geminiModel", "gemini-2.0-flash").toString();
    correction.batchSize   = s->value("batchSize", 20).toInt();
    correction.customInstruction = s->value("customInstruction", "").toString();
    s->endGroup();

    s->beginGroup("Update");
    update.enabled        = s->value("enabled", true).toBool();
    update.repoOwner      = s->value("repoOwner", "Tim0phy").toString();
    update.repoName       = s->value("repoName",  "YumuStudio").toString();
    update.skippedVersion = s->value("skippedVersion", "").toString();
    s->endGroup();

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
#ifdef Q_OS_WIN
    const QString secretPrefix = QStringLiteral("dpapi:");
#else
    const QString secretPrefix = QStringLiteral("keychain:");
#endif
    bool upgradedSecret = false;
    if (!m_translationSecretLoadFailed && !storedApiKey.isEmpty() && !storedApiKey.startsWith(secretPrefix)) {
        const QString encrypted = protectSecret(translation.apiKey, QStringLiteral("translation.apiKey"));
        if (!encrypted.isEmpty()) {
            s->beginGroup("Translation");
            s->setValue("apiKey", encrypted);
            s->endGroup();
            upgradedSecret = true;
        }
    }
    if (!m_correctionSecretLoadFailed && !storedCorrApiKey.isEmpty() && !storedCorrApiKey.startsWith(secretPrefix)) {
        const QString encrypted = protectSecret(correction.apiKey, QStringLiteral("correction.apiKey"));
        if (!encrypted.isEmpty()) {
            s->beginGroup("Correction");
            s->setValue("apiKey", encrypted);
            s->endGroup();
            upgradedSecret = true;
        }
    }
    if (upgradedSecret) s->sync();
#endif
    applyNetworkSettings();
}

void AppConfig::save() {
    auto *s = settings();

    s->beginGroup("System");
    s->setValue("language", system.language);
    s->setValue("theme", system.theme);
    s->setValue("checkUpdates", system.checkUpdates);
    s->setValue("preventSleep", system.preventSleep);
    s->setValue("useCustomTemp", system.useCustomTemp);
    s->setValue("tempPath", system.tempPath);
    s->setValue("proxyMode", system.proxyMode);
    s->setValue("proxyHost", system.proxyHost);
    s->setValue("proxyPort", system.proxyPort);
    s->setValue("onboardingDone", system.onboardingDone);
    s->setValue("learnMistakes",  system.learnMistakes);
    s->setValue("mistakeThreshold", system.mistakeThreshold);
    s->endGroup();

    s->beginGroup("Paths");
    s->setValue("ffmpeg", paths.ffmpegPath);
    s->setValue("transcribeCli", paths.transcribeCliPath);
    s->setValue("modelRoot", paths.modelRoot);
    s->setValue("engineRoot", paths.engineRoot);
    s->endGroup();

    s->beginGroup("Transcription");
    s->setValue("modelId", transcription.modelId);
    s->setValue("modelPath", transcription.modelPath);
    s->setValue("language", transcription.language);
    s->setValue("computeDevice", transcription.computeDevice);
    s->setValue("threads", transcription.threads);
    s->setValue("translate", transcription.translate);
    s->setValue("useGlossary", transcription.useGlossary);
    s->setValue("customPrompt", transcription.customPrompt);
    s->endGroup();

    s->beginGroup("Workspace");
    QVariantList sz;
    for (int v : workspace.topSplitSizes) sz << v;
    s->setValue("topSplitSizes", sz);
    s->endGroup();

    s->beginGroup("Preview");
    s->remove("lowResPreview");
    s->remove("previewWidth");
    s->remove("previewFpsCap");
    s->setValue("hardwarePreview", preview.hardwarePreview);
    s->setValue("volume", preview.volume);
    s->setValue("muted", preview.muted);
    s->endGroup();

    s->beginGroup("Translation");
    s->setValue("backend",     static_cast<int>(translation.backend));
    if (translation.apiKey.isEmpty() && m_translationSecretLoadFailed) {
        s->setValue("apiKey", m_translationStoredSecret);
    } else {
        const QString encrypted = protectSecret(translation.apiKey, QStringLiteral("translation.apiKey"));
        if (encrypted.isEmpty() && !translation.apiKey.isEmpty()) {
            qWarning("Secret protection failed; apiKey not persisted to settings.");
        } else {
            s->setValue("apiKey", encrypted);
            m_translationSecretLoadFailed = false;
            m_translationStoredSecret.clear();
        }
    }
    s->setValue("targetLang",  translation.targetLang);
    s->setValue("ollamaUrl",   translation.ollamaUrl);
    s->setValue("ollamaModel", translation.ollamaModel);
    s->setValue("geminiModel", translation.geminiModel);
    s->endGroup();

    s->beginGroup("Correction");
    s->setValue("backend", static_cast<int>(correction.backend));
    if (correction.apiKey.isEmpty() && m_correctionSecretLoadFailed) {
        s->setValue("apiKey", m_correctionStoredSecret);
    } else {
        const QString encrypted = protectSecret(correction.apiKey, QStringLiteral("correction.apiKey"));
        if (encrypted.isEmpty() && !correction.apiKey.isEmpty()) {
            qWarning("Secret protection failed; correction apiKey not persisted to settings.");
        } else {
            s->setValue("apiKey", encrypted);
            m_correctionSecretLoadFailed = false;
            m_correctionStoredSecret.clear();
        }
    }
    s->setValue("ollamaUrl",        correction.ollamaUrl);
    s->setValue("ollamaModel",      correction.ollamaModel);
    s->setValue("geminiModel",      correction.geminiModel);
    s->setValue("batchSize",        correction.batchSize);
    s->setValue("customInstruction", correction.customInstruction);
    s->endGroup();

    s->beginGroup("Update");
    s->setValue("enabled",        update.enabled);
    s->setValue("repoOwner",      update.repoOwner);
    s->setValue("repoName",       update.repoName);
    s->setValue("skippedVersion", update.skippedVersion);
    s->endGroup();

    s->sync();
    applyNetworkSettings();
}

void AppConfig::applyNetworkSettings() const {
    if (system.proxyMode == 0) {
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        return;
    }
    if (system.proxyMode == 2 && !system.proxyHost.trimmed().isEmpty() && system.proxyPort > 0) {
        QNetworkProxy proxy(QNetworkProxy::HttpProxy, system.proxyHost.trimmed(),
                            static_cast<quint16>(qBound(1, system.proxyPort, 65535)));
        QNetworkProxy::setApplicationProxy(proxy);
        return;
    }
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::DefaultProxy));
}
