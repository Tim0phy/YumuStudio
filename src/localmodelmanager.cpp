#include "localmodelmanager.h"
#include "appconfig.h"
#include "backendcatalog.h"
#include "downloadjob.h"
#include "securitypolicy.h"

#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVersionNumber>
#include <QStandardPaths>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>

static const QRegularExpression kDriveLetterRe(QStringLiteral("^[A-Za-z]:"));

namespace {

constexpr auto kEngine = "transcribe.cpp";

QString sizeLabel(qint64 bytes)
{
    if (bytes >= 1000000000)
        return QStringLiteral("~%1 GB").arg(QString::number(bytes / 1000000000.0, 'f', 1));
    return QStringLiteral("~%1 MB").arg(qRound(bytes / 1000000.0));
}

LocalModelSpec model(const QString &id, const QString &name, const QString &description,
                     const QString &repo, const QString &revision, const QString &fileName,
                     qint64 bytes, const QString &sha256,
                     int speed, int accuracy, const QStringList &languages,
                     bool acceptsHint, bool detectsLanguage,
                     const QStringList &tags = {})
{
    LocalModelSpec spec;
    spec.engine = QString::fromLatin1(kEngine);
    spec.id = id;
    spec.name = name;
    spec.description = description;
    spec.file.relativePath = fileName;
    spec.file.url = QUrl(QStringLiteral("https://huggingface.co/%1/resolve/%2/%3?download=true")
                             .arg(repo, revision, fileName));
    spec.file.mirrors << QUrl(QStringLiteral("https://huggingface.co/%1/resolve/%2/%3")
                                  .arg(repo, revision, fileName));
    spec.file.sha256 = sha256;
    spec.file.size = bytes;
    spec.category = accuracy >= 5 ? LocalModelManager::tr("高精度")
                   : (accuracy >= 4 ? LocalModelManager::tr("均衡") : LocalModelManager::tr("快速"));
    spec.sizeLabel = sizeLabel(bytes);
    spec.speedScore = qBound(1, speed, 5);
    spec.accuracyScore = qBound(1, accuracy, 5);
    spec.tags = tags;
    spec.languages = languages;
    spec.acceptsLanguageHint = acceptsHint;
    spec.supportsLanguageDetection = detectsLanguage;
    return spec;
}

QStringList masterLanguageCodes()
{
    return {
        "zh", "en", "de", "es", "ru", "ko", "fr", "ja", "pt", "tr", "pl", "ca",
        "nl", "ar", "sv", "it", "id", "hi", "fi", "vi", "he", "uk", "el", "ms",
        "cs", "ro", "da", "hu", "ta", "no", "th", "ur", "hr", "bg", "lt", "la",
        "mi", "ml", "cy", "sk", "te", "fa", "lv", "bn", "sr", "az", "sl", "kn",
        "et", "mk", "br", "eu", "is", "hy", "ne", "mn", "bs", "kk", "sq", "sw",
        "gl", "mr", "pa", "si", "km", "sn", "yo", "so", "af", "oc", "ka", "be",
        "tg", "sd", "gu", "am", "yi", "lo", "uz", "fo", "ht", "ps", "tk", "nn",
        "mt", "sa", "lb", "my", "bo", "tl", "mg", "as", "tt", "haw", "ln", "ha",
        "ba", "jw", "su", "yue"
    };
}

} // namespace

// ---------------------------------------------------------------------------
// File-system job: import / remove
// ---------------------------------------------------------------------------
namespace {

bool copyModelFile(const LocalModelSpec &spec, const QString &source, const QString &root,
                   QString *error)
{
    const QDir sourceDir(source);
    if (!sourceDir.exists()) {
        if (error) *error = LocalModelManager::tr("Source folder does not exist.");
        return false;
    }

    QString candidate;
    const QString direct = sourceDir.filePath(spec.file.relativePath);
    if (QFileInfo(direct).isFile()) {
        candidate = direct;
    } else {
        QDirIterator it(source, {spec.file.relativePath}, QDir::Files, QDirIterator::Subdirectories);
        if (it.hasNext()) candidate = it.next();
    }
    if (candidate.isEmpty()) {
        if (error) *error = LocalModelManager::tr("The selected folder does not contain %1.")
                                .arg(spec.file.relativePath);
        return false;
    }
    if (QFileInfo(candidate).isSymLink()
        || !SecurityPolicy::isPathInsideDirectory(candidate, source)) {
        if (error) *error = LocalModelManager::tr("The model file is outside the selected folder or is a symbolic link.");
        return false;
    }
    if (!spec.file.sha256.isEmpty()
        && !SecurityPolicy::verifyFileSha256(candidate, spec.file.sha256)) {
        if (error) *error = LocalModelManager::tr("The model file does not match the catalog SHA-256.");
        return false;
    }

    const QString destination = LocalModelManager::modelPath(spec, root);
    if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
        if (error) *error = LocalModelManager::tr("Cannot create the model directory.");
        return false;
    }
    QFile::remove(destination);
    if (!QFile::copy(candidate, destination)) {
        if (error) *error = LocalModelManager::tr("Cannot copy the model file.");
        return false;
    }
    return true;
}

} // namespace

class ModelFileWorker : public QObject {
    Q_OBJECT
public:
    enum class Kind { Import, Remove };

    Kind kind = Kind::Import;
    LocalModelSpec spec;
    QString source;
    QString root;

public slots:
    void run() {
        bool ok = false;
        QString error;
        switch (kind) {
        case Kind::Import:
            ok = copyModelFile(spec, source, root, &error)
                 && LocalModelManager::isInstalled(spec, root);
            if (!ok && error.isEmpty())
                error = tr("The imported model is incomplete.");
            break;
        case Kind::Remove:
            ok = QDir(LocalModelManager::modelDir(spec.engine, spec.id, root)).removeRecursively();
            if (!ok) error = tr("Could not delete the model folder.");
            break;
        }
        emit done(ok, error);
    }

signals:
    void done(bool ok, const QString &error);
};

LocalModelManager::LocalModelManager(QObject *parent)
    : QObject(parent), m_network(new QNetworkAccessManager(this)) {
    m_network->setProxy(QNetworkProxy::applicationProxy());
}

QList<LocalModelSpec> LocalModelManager::catalog() {
    const QStringList parakeetLangs = {
        "bg", "hr", "cs", "da", "nl", "en", "et", "fi", "fr", "de", "el", "hu",
        "it", "lv", "lt", "mt", "pl", "pt", "ro", "ru", "sk", "sl", "es", "sv", "uk"
    };
    const QStringList qwenLangs = {
        "zh", "en", "yue", "ar", "de", "fr", "es", "pt", "id", "it", "ko", "ru",
        "th", "vi", "ja", "tr", "hi", "ms", "nl", "sv", "da", "fi", "pl", "cs",
        "fil", "fa", "el", "ro", "hu", "mk"
    };
    const QStringList cohereLangs = {
        "en", "fr", "de", "es", "it", "pt", "nl", "pl", "el", "ar", "ja", "zh", "vi", "ko"
    };
    const QStringList nemotronLangs = {
        "en", "es", "fr", "de", "it", "pt", "nl", "tr", "ru", "uk", "pl", "cs",
        "sk", "bg", "hr", "ro", "hu", "sv", "da", "fi", "et", "ar", "hi", "ja",
        "ko", "zh", "vi"
    };
    const QStringList graniteLangs = {"en", "fr", "de", "es", "pt", "it", "ja"};

    QList<LocalModelSpec> result;
    result << model("parakeet_unified_en", "Parakeet Unified English",
        tr("英文專用，速度最快且準確度高。"),
        "handy-computer/parakeet-unified-en-0.6b-gguf",
        "7e948f21b7bdbac698d3318db9d350f1096f3b6c",
        "parakeet-unified-en-0.6b-Q8_0.gguf", 731357568,
        "4b50b6dd862bf6e346929aaf4f5eaacec003bfa3f56462d6c874b41ef2f38795",
        5, 5, {"en"}, true, false, {tr("推薦"), tr("僅英文")});

    result << model("parakeet_v2", "Parakeet v2",
        tr("英文專用，低延遲且準確度穩定。"),
        "handy-computer/parakeet-tdt-0.6b-v2-gguf",
        "07cee0616125a08ef619729bb47f40ef747e4bc4",
        "parakeet-tdt-0.6b-v2-Q8_0.gguf", 729574912,
        "f0d0e99cebb6d3b83f1f7069b82b5d3c2e39a54545b0da039cb4bafd9c4e5caa",
        5, 5, {"en"}, true, false, {tr("僅英文")});

    result << model("parakeet_v3", "Parakeet v3",
        tr("25 種歐洲語言，自動偵測語言。"),
        "handy-computer/parakeet-tdt-0.6b-v3-gguf",
        "85ac09ea12fc4b1112fa76810059364bc6adc9de",
        "parakeet-tdt-0.6b-v3-Q8_0.gguf", 739508576,
        "5859f77944efcd8eafa23a6350731960b2b55b2203df51f319665c807d802cc7",
        4, 5, parakeetLangs, false, true, {tr("推薦"), tr("多語言")});

    result << model("orukeet", "Orukeet",
        tr("Parakeet v3 的多語言改良版本。"),
        "handy-computer/orukeet-gguf",
        "c5511a3850fce1cbbfa5d94ef815966e1d99275f",
        "orukeet-Q8_0.gguf", 739508704,
        "68cd64b2a6c3c747f0a9f109884ed75b277c266c0fb8e5888c5a9f4d824fb9f7",
        4, 5, parakeetLangs, false, true, {tr("多語言")});

    result << model("whisper_large_v3_turbo", "Whisper large-v3-turbo",
        tr("100 種語言，兼顧準確度與速度。"),
        "handy-computer/whisper-large-v3-turbo-gguf",
        "d222c9f621c1128299248f2ded4d8a1820519780",
        "whisper-large-v3-turbo-Q8_0.gguf", 886381824,
        "d5e65f2b0828802ae2c231673d31982cebe3a778c95d9494a9f3efee6bd17448",
        4, 5, {"*"}, true, true, {tr("推薦"), tr("多語言")});

    result << model("qwen3_asr06_b", "Qwen3-ASR 0.6B",
        tr("30 種語言，中文與粵語表現突出。"),
        "handy-computer/Qwen3-ASR-0.6B-gguf",
        "e4e16599b900eb0cb36e524514756bb92eb092b7",
        "Qwen3-ASR-0.6B-Q8_0.gguf", 850423456,
        "f081b2d5e23bd669d92cc331d722a8a0681943b8e6f34b48996fd5c319b5acd8",
        3, 5, qwenLangs, true, true, {tr("推薦"), tr("多語言")});

    result << model("qwencleo_asr_1_7b", "QwenCleo-ASR 1.7B",
        tr("阿拉伯語專用高精度模型。"),
        "reomar15/QwenCleo-ASR-transcribe-cpp-GGUF",
        "08c66976a0496e1e3f1a88965eea123631e634fa",
        "QwenCleo-ASR-1.7B-Q8_0.gguf", 2185030816,
        "43bae9d5d7a26684b4a0faf1abc6e872b5825cc9147dbb7200da9ff4c5d12f87",
        2, 4, {"ar"}, true, false, {tr("高精度"), tr("阿拉伯語")});

    result << model("ivrit_whisper_large_v3_turbo", "ivrit.ai Whisper large-v3-turbo",
        tr("希伯來語微調模型。"),
        "adolan/ivrit-whisper-large-v3-turbo-gguf",
        "a12befaff80add995ac6a8fe10cbb7f38438c7b5",
        "ivrit-whisper-large-v3-turbo-Q8_0.gguf", 886381536,
        "23756afa3d3c52cd3cb55e259c8373373eba6d19c3858a67531ba2772b7f272f",
        4, 3, {"he"}, true, false, {tr("希伯來語")});

    result << model("sense_voice_small", "SenseVoice Small",
        tr("中文、粵語、英日韓，速度快。"),
        "handy-computer/SenseVoiceSmall-gguf",
        "4a08b8e900b38a977e32eb08d5d0697d6e72ba04",
        "SenseVoiceSmall-Q8_0.gguf", 252684608,
        "6c759ee4c9748c9b3f7a5a60ca74f0f7e685fb9d45d1378fce7cfd62f59adf29",
        5, 4, {"zh", "yue", "en", "ja", "ko"}, true, true, {tr("快速"), tr("中文")});

    result << model("cohere_transcribe", "Cohere Transcribe",
        tr("14 種語言，英文與歐語準確度極高。"),
        "handy-computer/cohere-transcribe-03-2026-gguf",
        "dfa4adebb64f3076b7b6b90b721275cc069cb421",
        "cohere-transcribe-03-2026-Q8_0.gguf", 2410655232,
        "931916663432fd895423a4291a8400221802b288967ca2d435fc5e3141c9e71e",
        5, 5, cohereLangs, true, false, {tr("高精度"), tr("多語言")});

    result << model("underdog_bark_3_pro", "Underdog Bark 3.0 Pro",
        tr("英文專用，準確度接近大型模型。"),
        "joshthomasdev/underdog-bark-3.0-pro-gguf",
        "5c10586263806666c0a8b4905a3346a7c679803e",
        "underdog-bark-3.0-pro-Q8_0.gguf", 739508480,
        "472d151cc1546bd30629c4c25df3a8e555e8990845843ddafe76800c640e9865",
        4, 5, {"en"}, false, false, {tr("僅英文")});

    result << model("underdog_bark_3_clean", "Underdog Bark 3.0 Clean",
        tr("英文專用，偏重乾淨輸出。"),
        "joshthomasdev/underdog-bark-3.0-clean-gguf",
        "868701fd53d62c59d759ed1d79e095118f3fa7b9",
        "underdog-bark-3.0-clean-Q8_0.gguf", 739508480,
        "42ec2f70a3d14842e322391baf5186b2829f271cc7e396aed25580135ae46fae",
        4, 4, {"en"}, false, false, {tr("僅英文")});

    result << model("parakeet_ultra", "Parakeet Ultra",
        tr("Parakeet v3 的改良版，多語言且更準確。"),
        "handy-computer/parakeet-ultra-gguf",
        "a1539be1b849ea7463b88343e5277b373d0c4ea9",
        "parakeet-ultra-Q8_0.gguf", 740363168,
        "007a59761e9258779f189df396b50d12b83bb5b79e66df4b955c230d2f2a0a59",
        4, 5, parakeetLangs, false, true, {tr("推薦"), tr("多語言")});

    result << model("nemotron_3_5_asr", "Nemotron 3.5 ASR",
        tr("27 種語言，支援即時串流。"),
        "handy-computer/nemotron-3.5-asr-streaming-0.6b-gguf",
        "53ce288f69326b415aeef030cfcb02a08a8096dd",
        "nemotron-3.5-asr-streaming-0.6b-Q8_0.gguf", 751094240,
        "b94545b313b3223fda7b2857a52681da813935c2127643d1e9ff0c23d988089c",
        3, 4, nemotronLangs, true, true, {tr("多語言")});

    result << model("gigaam_v3", "GigaAM v3",
        tr("俄羅斯語專用模型。"),
        "handy-computer/gigaam-v3-e2e-rnnt-gguf",
        "3efd5b39882ceadca5570a8fb9fa1a2c801d6d6d",
        "gigaam-v3-e2e-rnnt-Q8_0.gguf", 273724832,
        "78d63b47723b7f8d78c6113a6ef983b5a86e2a86f6c273e1f5cb6967b1c4467a",
        4, 4, {"ru"}, false, false, {tr("俄語")});

    result << model("nb_whisper_medium", "NB-Whisper Medium",
        tr("挪威語微調模型。"),
        "NbAiLab/nb-whisper-medium",
        "0ed074d5985bd56ca4140159a9dbffbc3fb5117e",
        "ggml-model-q5_0.bin", 539212484,
        "18733de634af639a43b0f8c5f5a2ea0920de4c5b32a5570ec130981581c0e5e7",
        3, 4, {"no"}, true, false, {tr("挪威語")});

    result << model("granite_speech_5", "Granite Speech 5.0",
        tr("7 種語言，輕量 CTC 模型。"),
        "17slever17/granite-speech-5.0-470m-turboctc-multilingual-GGUF",
        "62f64d9d5ad35989b06caf199cafe7155944a22b",
        "granite-speech-5.0-470m-turboctc-multilingual-Q8_0.gguf", 505663136,
        "f3efdc05b85b3a764bb5bb7022e69f61cafcecc11605c881c6396a6ed07ec91b",
        3, 4, graniteLangs, false, true, {tr("多語言")});

    if (AppConfig::instance().system.language == "en") {
        for (auto &spec : result) {
            spec.category = spec.accuracyScore >= 5 ? tr("High accuracy")
                           : (spec.accuracyScore >= 4 ? tr("Balanced") : tr("Fast"));
            for (auto &tag : spec.tags) {
                if (tag == tr("推薦")) tag = tr("Recommended");
                else if (tag == tr("僅英文")) tag = tr("English only");
                else if (tag == tr("多語言")) tag = tr("Multilingual");
            }
        }
        for (auto &spec : result) {
            if (spec.id == "parakeet_unified_en") spec.description = tr("English-only; the fastest model with high accuracy.");
            else if (spec.id == "parakeet_v2") spec.description = tr("English-only; low latency with stable accuracy.");
            else if (spec.id == "parakeet_v3") spec.description = tr("25 European languages with automatic detection.");
            else if (spec.id == "orukeet") spec.description = tr("An improved multilingual Parakeet v3.");
            else if (spec.id == "whisper_large_v3_turbo") spec.description = tr("100 languages with a strong speed/accuracy balance.");
            else if (spec.id == "qwen3_asr06_b") spec.description = tr("30 languages; particularly strong in Chinese and Cantonese.");
            else if (spec.id == "qwencleo_asr_1_7b") spec.description = tr("High-accuracy Arabic model.");
            else if (spec.id == "ivrit_whisper_large_v3_turbo") spec.description = tr("Hebrew fine-tune of Whisper large-v3-turbo.");
            else if (spec.id == "sense_voice_small") spec.description = tr("Fast Chinese, Cantonese, English, Japanese and Korean.");
            else if (spec.id == "cohere_transcribe") spec.description = tr("14 languages with very high English and European accuracy.");
            else if (spec.id == "underdog_bark_3_pro") spec.description = tr("English-only; accuracy close to larger models.");
            else if (spec.id == "underdog_bark_3_clean") spec.description = tr("English-only, tuned for clean output.");
            else if (spec.id == "parakeet_ultra") spec.description = tr("Improved multilingual Parakeet v3.");
            else if (spec.id == "nemotron_3_5_asr") spec.description = tr("27 languages with streaming support.");
            else if (spec.id == "gigaam_v3") spec.description = tr("Russian-only model.");
            else if (spec.id == "nb_whisper_medium") spec.description = tr("Norwegian fine-tune of Whisper medium.");
            else if (spec.id == "granite_speech_5") spec.description = tr("Lightweight 7-language CTC model.");
        }
    }
    return result;
}

QList<LocalEngineSpec> LocalModelManager::engines() {
    const QString installed = BackendCatalog::installedVersion(
        "transcribe.cpp", "auto");
    LocalEngineSpec engine{
        "transcribe.cpp",
        "transcribe.cpp · CPU + Vulkan",
        tr("單一本地推理引擎，支援全部 17 個 GGUF 模型；自動使用 Vulkan，沒有可用 GPU 時回到 CPU。"),
        installed.isEmpty() ? tr("未安裝") : installed,
        QUrl("https://api.github.com/repos/handy-computer/transcribe.cpp/releases?per_page=30"),
        QUrl("https://github.com/handy-computer/transcribe.cpp/releases")
    };
    if (AppConfig::instance().system.language == "en") {
        engine.description = tr("One local runtime for all 17 GGUF models. Uses Vulkan when available and falls back to CPU.");
        if (installed.isEmpty()) engine.installedVersion = tr("Not installed");
    }
    return {engine};
}

LocalModelSpec LocalModelManager::find(const QString &modelId, bool *found) {
    for (const auto &spec : catalog()) {
        if (spec.id.compare(modelId, Qt::CaseInsensitive) == 0) {
            if (found) *found = true;
            return spec;
        }
    }
    if (found) *found = false;
    return {};
}

QStringList LocalModelManager::supportedLanguageCodes(const QString &, const QString &modelId) {
    bool found = false;
    const LocalModelSpec spec = find(modelId, &found);
    if (!found) return {"auto", "zh", "en"};

    QStringList codes;
    if (spec.supportsLanguageDetection)
        codes << "auto";
    codes << (spec.languages.contains("*") ? masterLanguageCodes() : spec.languages);
    codes.removeDuplicates();
    return codes;
}

QStringList LocalModelManager::allLanguageCodes() {
    QStringList codes;
    for (const auto &spec : catalog()) {
        for (const QString &code : spec.languages)
            if (code != "*") codes << code;
    }
    codes.removeDuplicates();

    // Keep the stable, human-curated ordering from the master list.
    QStringList ordered;
    for (const QString &code : masterLanguageCodes())
        if (codes.contains(code)) ordered << code;
    for (const QString &code : codes)
        if (!ordered.contains(code)) ordered << code;
    return ordered;
}

bool LocalModelManager::supportsLanguage(const LocalModelSpec &spec, const QString &code) {
    const QString normalized = code.trimmed().toLower();
    if (normalized.isEmpty()) return true;
    if (normalized == "auto") return spec.supportsLanguageDetection;
    return spec.languages.contains("*") || spec.languages.contains(normalized);
}

QString LocalModelManager::defaultLanguage(const LocalModelSpec &spec) {
    if (spec.languages.contains("*") || spec.languages.contains("en")) return "en";
    return spec.languages.isEmpty() ? "auto" : spec.languages.first();
}

QString LocalModelManager::resolveLanguage(const LocalModelSpec &spec, const QString &requested) {
    const QString code = requested.trimmed().toLower();
    // A no-hint head (Parakeet v3, Underdog, GigaAM, Granite) must receive no
    // language at all; the runner maps "auto" to a null hint.
    if (!spec.acceptsLanguageHint) return "auto";
    if (code.isEmpty() || code == "auto")
        return spec.supportsLanguageDetection ? "auto" : defaultLanguage(spec);
    if (spec.languages.contains("*") || spec.languages.contains(code)) return code;
    return defaultLanguage(spec);
}

QString LocalModelManager::languageDisplayName(const QString &code) {
    static const QHash<QString, QString> names = {
        {"auto", "自動檢測"}, {"zh", "中文"}, {"en", "English"}, {"de", "Deutsch"}, {"es", "Español"},
        {"ru", "Русский"}, {"ko", "한국어"}, {"fr", "Français"}, {"ja", "日本語"}, {"pt", "Português"},
        {"tr", "Türkçe"}, {"pl", "Polski"}, {"ca", "Català"}, {"nl", "Nederlands"}, {"ar", "العربية"},
        {"sv", "Svenska"}, {"it", "Italiano"}, {"id", "Bahasa Indonesia"}, {"hi", "हिन्दी"}, {"fi", "Suomi"},
        {"vi", "Tiếng Việt"}, {"he", "עברית"}, {"uk", "Українська"}, {"el", "Ελληνικά"}, {"ms", "Bahasa Melayu"},
        {"cs", "Čeština"}, {"ro", "Română"}, {"da", "Dansk"}, {"hu", "Magyar"}, {"ta", "தமிழ்"},
        {"no", "Norsk"}, {"th", "ไทย"}, {"ur", "اردو"}, {"hr", "Hrvatski"}, {"bg", "Български"},
        {"lt", "Lietuvių"}, {"la", "Latine"}, {"mi", "Māori"}, {"ml", "മലയാളം"}, {"cy", "Cymraeg"},
        {"sk", "Slovenčina"}, {"te", "తెలుగు"}, {"fa", "فارسی"}, {"lv", "Latviešu"}, {"bn", "বাংলা"},
        {"sr", "Српски"}, {"az", "Azərbaycanca"}, {"sl", "Slovenščina"}, {"kn", "ಕನ್ನಡ"}, {"et", "Eesti"},
        {"mk", "Македонски"}, {"br", "Brezhoneg"}, {"eu", "Euskara"}, {"is", "Íslenska"}, {"hy", "Հայերեն"},
        {"ne", "नेपाली"}, {"mn", "Монгол"}, {"bs", "Bosanski"}, {"kk", "Қазақша"}, {"sq", "Shqip"},
        {"sw", "Kiswahili"}, {"gl", "Galego"}, {"mr", "मराठी"}, {"pa", "ਪੰਜਾਬੀ"}, {"si", "සිංහල"},
        {"km", "ខ្មែរ"}, {"sn", "ChiShona"}, {"yo", "Yorùbá"}, {"so", "Soomaali"}, {"af", "Afrikaans"},
        {"oc", "Occitan"}, {"ka", "ქართული"}, {"be", "Беларуская"}, {"tg", "Тоҷикӣ"}, {"sd", "سنڌي"},
        {"gu", "ગુજરાતી"}, {"am", "አማርኛ"}, {"yi", "ייִדיש"}, {"lo", "ລາວ"}, {"uz", "Oʻzbekcha"},
        {"fo", "Føroyskt"}, {"ht", "Kreyòl ayisyen"}, {"ps", "پښتو"}, {"tk", "Türkmençe"}, {"nn", "Nynorsk"},
        {"mt", "Malti"}, {"sa", "संस्कृतम्"}, {"lb", "Lëtzebuergesch"}, {"my", "မြန်မာ"}, {"bo", "བོད་ཡིག"},
        {"tl", "Filipino"}, {"mg", "Malagasy"}, {"as", "অসমীয়া"}, {"tt", "Татарча"}, {"haw", "ʻŌlelo Hawaiʻi"},
        {"ln", "Lingála"}, {"ha", "Hausa"}, {"ba", "Башҡортса"}, {"jw", "Basa Jawa"}, {"su", "Basa Sunda"},
        {"yue", "廣東話"}
    };
    const QString normalized = code.trimmed().toLower();
    return names.value(normalized, QString("Language (%1)").arg(code.toUpper()));
}

QString LocalModelManager::defaultRoot() {
    if (AppConfig::isPortableMode())
        return QDir(AppConfig::portableRoot()).filePath("models");
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/models";
}

QString LocalModelManager::modelDir(const QString &engine, const QString &id, const QString &root) {
    const QString base = root.trimmed().isEmpty() ? defaultRoot() : root;
    return QDir(base).filePath(engine.toLower().replace(" ", "-") + "/" + id);
}

QString LocalModelManager::modelPath(const LocalModelSpec &spec, const QString &root) {
    return QDir(modelDir(spec.engine, spec.id, root)).filePath(spec.file.relativePath);
}

bool LocalModelManager::isInstalled(const LocalModelSpec &spec, const QString &root) {
    const QFileInfo file(modelPath(spec, root));
    if (!file.isFile() || file.size() <= 0) return false;
    return spec.file.size < 0 || file.size() == spec.file.size;
}

QString LocalModelManager::installedCacheKey(const QString &engine, const QString &root) const {
    return engine.trimmed().toLower() + QStringLiteral("|") + root;
}

QStringList LocalModelManager::installed(const QString &engine, const QString &root) {
    const QString key = installedCacheKey(engine, root);
    auto it = m_installedCache.constFind(key);
    if (it != m_installedCache.constEnd()) return it.value();
    QStringList out;
    for (const auto &s : catalog())
        if (s.engine.compare(engine, Qt::CaseInsensitive) == 0 && isInstalled(s, root))
            out << s.id;
    m_installedCache.insert(key, out);
    return out;
}

void LocalModelManager::download(const LocalModelSpec &spec, const QString &root) {
    if (m_downloadJob || isFileJobBusy()) {
        emit finished(spec.engine, spec.id, false, tr("Another model download is already running."));
        return;
    }
    m_current = spec;
    m_root = root;
    m_userCancelled = false;
    if (!QDir().mkpath(modelDir(spec.engine, spec.id, root))) {
        emit finished(spec.engine, spec.id, false,
                      tr("Cannot create model directory: %1")
                          .arg(QDir::toNativeSeparators(modelDir(spec.engine, spec.id, root))));
        return;
    }
    m_installedCache.remove(installedCacheKey(spec.engine, root));
    downloadNext();
}

void LocalModelManager::downloadNext() {
    const LocalModelFile &modelFile = m_current.file;
    const QString relative = QDir::fromNativeSeparators(modelFile.relativePath);
    if (relative.isEmpty() || relative.startsWith('/')
        || kDriveLetterRe.match(relative).hasMatch()
        || relative.split('/', Qt::SkipEmptyParts).contains("..")) {
        finish(false, tr("The model file path is invalid."));
        return;
    }
    const QString path = modelPath(m_current, m_root);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        finish(false, tr("Cannot create model directory: %1")
                          .arg(QDir::toNativeSeparators(QFileInfo(path).absolutePath())));
        return;
    }

    const auto existingFileValid = [&]() {
        if (!QFileInfo::exists(path) || QFileInfo(path).size() <= 0) return false;
        return modelFile.size < 0 || QFileInfo(path).size() == modelFile.size;
    };
    if (existingFileValid()) {
        emit progress(m_current.engine, m_current.id, 1, 1);
        finish(true, tr("Model ready."));
        return;
    }
    QFile::remove(path);

    QList<DownloadJob::Source> sources;
    sources << DownloadJob::Source{modelFile.url, modelFile.sha256, modelFile.size};
    for (const QUrl &mirror : modelFile.mirrors)
        if (mirror != modelFile.url)
            sources << DownloadJob::Source{mirror, modelFile.sha256, modelFile.size};

    m_downloadJob = new DownloadJob(this);
    connect(m_downloadJob, &DownloadJob::progress, this,
            [this](qint64 received, qint64 total) {
        emit progress(m_current.engine, m_current.id, received, qMax<qint64>(total, 1));
    });
    connect(m_downloadJob, &DownloadJob::finished, this,
            [this](bool ok, const QString &message) {
        DownloadJob *job = m_downloadJob;
        m_downloadJob = nullptr;
        if (job) job->deleteLater();
        if (m_userCancelled) { finish(false, tr("Cancelled by user.")); return; }
        finish(ok, message);
    });
    DownloadJob::Request request;
    request.destinationPath = path;
    request.sources = sources;
    m_downloadJob->start(request);
}

void LocalModelManager::finish(bool ok, const QString &message) {
    m_installedCache.remove(installedCacheKey(m_current.engine, m_root));
    emit progress(m_current.engine, m_current.id, ok ? 1 : 0, 1);
    emit finished(m_current.engine, m_current.id, ok, message);
}

void LocalModelManager::cancel() {
    m_userCancelled = true;
    if (m_downloadJob && m_downloadJob->isRunning()) m_downloadJob->cancel();
}

bool LocalModelManager::remove(const LocalModelSpec &spec, const QString &root) {
    const bool ok = QDir(modelDir(spec.engine, spec.id, root)).removeRecursively();
    m_installedCache.remove(installedCacheKey(spec.engine, root));
    return ok;
}

bool LocalModelManager::importFolder(const LocalModelSpec &spec, const QString &source,
                                     const QString &root, QString *error) {
    const bool ok = copyModelFile(spec, source, root, error) && isInstalled(spec, root);
    if (!ok && error && error->isEmpty())
        *error = tr("The imported model is incomplete.");
    m_installedCache.remove(installedCacheKey(spec.engine, root));
    return ok;
}

void LocalModelManager::startFileJob(ModelFileWorker *worker) {
    auto *thread = new QThread(this);
    m_fileThread = thread;
    worker->moveToThread(thread);
    connect(thread, &QThread::started, worker, &ModelFileWorker::run);
    connect(worker, &ModelFileWorker::done, thread, &QThread::quit);
    connect(worker, &ModelFileWorker::done, this, [this] { m_fileThread = nullptr; });
    connect(thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void LocalModelManager::importFolderAsync(const LocalModelSpec &spec, const QString &source,
                                          const QString &root) {
    if (isFileJobBusy() || m_downloadJob) {
        emit importFinished(spec.engine, spec.id, false, tr("Another model operation is already running."));
        return;
    }
    auto *worker = new ModelFileWorker;
    worker->kind = ModelFileWorker::Kind::Import;
    worker->spec = spec;
    worker->source = source;
    worker->root = root;
    connect(worker, &ModelFileWorker::done, this,
            [this, spec, root](bool ok, const QString &error) {
        m_installedCache.remove(installedCacheKey(spec.engine, root));
        emit importFinished(spec.engine, spec.id, ok, ok ? tr("Model ready.") : error);
    });
    startFileJob(worker);
}

void LocalModelManager::removeAsync(const LocalModelSpec &spec, const QString &root) {
    if (isFileJobBusy() || m_downloadJob) {
        emit removeFinished(spec.engine, spec.id, false, tr("Another model operation is already running."));
        return;
    }
    auto *worker = new ModelFileWorker;
    worker->kind = ModelFileWorker::Kind::Remove;
    worker->spec = spec;
    worker->root = root;
    connect(worker, &ModelFileWorker::done, this,
            [this, spec, root](bool ok, const QString &error) {
        m_installedCache.remove(installedCacheKey(spec.engine, root));
        emit removeFinished(spec.engine, spec.id, ok, ok ? tr("Model deleted.") : error);
    });
    startFileJob(worker);
}

void LocalModelManager::checkEngineUpdates() {
    for (auto *reply : m_updateReplies) {
        reply->abort();
        reply->deleteLater();
    }
    m_updateReplies.clear();
    for (const auto &engine : engines()) {
        QNetworkRequest request(engine.releaseApi);
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("YumuStudio/2.0"));
        request.setRawHeader("Accept", "application/vnd.github+json");
        request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
        auto *reply = m_network->get(request);
        m_updateReplies.insert(engine.id, reply);
        QTimer::singleShot(60000, reply, [reply] {
            if (reply->isRunning()) reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, engine] {
            m_updateReplies.remove(engine.id);
            const auto settle = [this, engine](bool ok, const QString &latest,
                                               bool update, const QString &message) {
                emit engineUpdateFinished(engine.id, ok, engine.installedVersion,
                                          latest, update, message);
            };
            if (reply->error() != QNetworkReply::NoError) {
                const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const QString message = (status == 403 || status == 429)
                    ? tr("GitHub API is rate limiting requests; try again later.")
                    : reply->errorString();
                settle(false, {}, false, message);
                reply->deleteLater();
                return;
            }
            QJsonParseError parseError;
            const auto document = QJsonDocument::fromJson(reply->readAll(), &parseError);
            if (parseError.error != QJsonParseError::NoError || document.isNull()) {
                settle(false, {}, false, tr("Update service returned invalid JSON."));
                reply->deleteLater();
                return;
            }
            QString latest;
            if (document.isArray()) {
                QString firstTag;
                for (const QJsonValue &value : document.array()) {
                    const QJsonObject release = value.toObject();
                    if (release.value("draft").toBool()) continue;
                    const QString tag = release.value("tag_name").toString();
                    if (tag.isEmpty()) continue;
                    if (firstTag.isEmpty()) firstTag = tag;
                    if (!release.value("prerelease").toBool()) { latest = tag; break; }
                }
                if (latest.isEmpty()) latest = firstTag;
            } else {
                latest = document.object().value("tag_name").toString();
            }
            if (latest.isEmpty()) {
                settle(false, {}, false, tr("Release version was not found."));
                reply->deleteLater();
                return;
            }
            QString normalizedLatest = latest;
            if (normalizedLatest.startsWith('v', Qt::CaseInsensitive))
                normalizedLatest.remove(0, 1);
            QString normalizedCurrent = engine.installedVersion;
            if (normalizedCurrent.startsWith('v', Qt::CaseInsensitive))
                normalizedCurrent.remove(0, 1);
            const QVersionNumber current = QVersionNumber::fromString(normalizedCurrent);
            const QVersionNumber remote = QVersionNumber::fromString(normalizedLatest);
            const bool comparable = !current.isNull() && !remote.isNull();
            settle(true, latest, comparable && remote > current, tr("Latest release checked."));
            reply->deleteLater();
        });
    }
}

#include "localmodelmanager.moc"
