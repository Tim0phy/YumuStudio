#include "backendcatalog.h"
#include "appconfig.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>

namespace {

constexpr auto kTranscribeEngine = "transcribe.cpp";
constexpr auto kTranscribeVariant = "auto";
constexpr auto kTranscribeVersion = "0.4.2";

constexpr auto kApiWheel =
    "https://files.pythonhosted.org/packages/b3/fa/"
    "7bbe86d8d8ce396943615dfb649dbcc524442141241854ab7e904358cb15/"
    "transcribe_cpp-0.4.2-py3-none-any.whl";
constexpr auto kNativeWheel =
    "https://files.pythonhosted.org/packages/64/fe/"
    "1c76d4afdc60e993db819c89af80719f0fb654180286581f6c6ccb287235/"
    "transcribe_cpp_native-0.4.2-py3-none-win_amd64.whl";

} // namespace

QList<BackendSpec> BackendCatalog::all()
{
    BackendSpec spec;
    spec.engineId = QString::fromLatin1(kTranscribeEngine);
    spec.variantId = QString::fromLatin1(kTranscribeVariant);
    spec.name = QObject::tr("transcribe.cpp · CPU + Vulkan");
    spec.description = QObject::tr("單一本地推理引擎，支援 Whisper、Parakeet、Qwen3-ASR、SenseVoice、Cohere 等 17 個 GGUF 模型；自動選用 Vulkan，沒有可用 GPU 時回到 CPU。");
    spec.sizeHint = QObject::tr("約 18 MB（另需共享 Python）");
    spec.requirementNote = QObject::tr("所有模型共用；NVIDIA、AMD、Intel GPU 均透過 Vulkan。");
    spec.version = QString::fromLatin1(kTranscribeVersion);
    spec.pipPackages = {QString::fromLatin1(kApiWheel), QString::fromLatin1(kNativeWheel)};
    spec.pipPackageHashes = {
        {QString::fromLatin1(kApiWheel),
         QStringLiteral("dbbdef5febf1f786730ef1bb038f732cd2264b544aa1177ff335ef061741bb2e")},
        {QString::fromLatin1(kNativeWheel),
         QStringLiteral("64bc2f383b27fdd3a31e84232df4ecfe063bfd08879a17f13136b7a27c1903d2")}
    };
    return {spec};
}

QList<BackendSpec> BackendCatalog::forEngine(const QString &engineId)
{
    QList<BackendSpec> specs;
    for (const BackendSpec &spec : all())
        if (spec.engineId.compare(engineId, Qt::CaseInsensitive) == 0) specs << spec;
    return specs;
}

BackendSpec BackendCatalog::find(const QString &engineId, const QString &variantId, bool *found)
{
    for (const BackendSpec &spec : all()) {
        if (spec.engineId.compare(engineId, Qt::CaseInsensitive) == 0
            && spec.variantId.compare(variantId, Qt::CaseInsensitive) == 0) {
            if (found) *found = true;
            return spec;
        }
    }
    if (found) *found = false;
    return {};
}

QString BackendCatalog::variantLabel(const QString &variantId)
{
    if (variantId == QLatin1String(kTranscribeVariant)) return QObject::tr("CPU + Vulkan（自動）");
    return variantId;
}

QString BackendCatalog::installRoot()
{
    const QString configured = AppConfig::instance().paths.engineRoot.trimmed();
    if (!configured.isEmpty()) return configured;
    if (AppConfig::isPortableMode())
        return QDir(AppConfig::portableRoot()).filePath("engines");
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .filePath("engines");
}

QString BackendCatalog::variantDir(const QString &engineId, const QString &variantId)
{
    const QString folder = QString(engineId).replace(' ', '-').toLower();
    return QDir(installRoot()).filePath(folder + "/" + variantId.toLower());
}

QString BackendCatalog::manifestPath(const QString &engineId, const QString &variantId)
{
    return QDir(variantDir(engineId, variantId)).filePath("install.json");
}

QString BackendCatalog::pythonRoot()
{
    return QDir(installRoot()).filePath("python");
}

QString BackendCatalog::pythonExecutable()
{
    const QString exe = QDir(pythonRoot()).filePath("python.exe");
    return QFileInfo::exists(exe) ? exe : QString();
}

QString BackendCatalog::pythonSitePackages()
{
    return QDir(pythonRoot()).filePath("Lib/site-packages");
}

bool BackendCatalog::isPythonRuntimeReady()
{
    return !pythonExecutable().isEmpty() && QFileInfo::exists(pythonSitePackages());
}

QJsonObject BackendCatalog::readManifest(const QString &engineId, const QString &variantId)
{
    QFile file(manifestPath(engineId, variantId));
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    return document.isObject() ? document.object() : QJsonObject();
}

bool BackendCatalog::writeManifest(const QString &engineId, const QString &variantId,
                                   const QJsonObject &manifest)
{
    const QString path = manifestPath(engineId, variantId);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    file.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
    return true;
}

bool BackendCatalog::isInstalled(const QString &engineId, const QString &variantId)
{
    const QJsonObject manifest = readManifest(engineId, variantId);
    if (manifest.isEmpty() || !manifest.value("complete").toBool()) return false;
    if (!isPythonRuntimeReady()) return false;
    // The manifest alone survives a manually damaged site-packages tree. The
    // API package is the cheap proof that the shared runtime is still present;
    // the installer's final import probe proves it can actually load.
    return QFileInfo::exists(QDir(pythonSitePackages()).filePath("transcribe_cpp/__init__.py"));
}

bool BackendCatalog::activateVariant(const QString &engineId, const QString &variantId)
{
    if (!isInstalled(engineId, variantId)) return false;
    const QString python = pythonExecutable();
    if (python.isEmpty()) return false;

    AppConfig &config = AppConfig::instance();
    config.paths.engineRoot = installRoot();
    config.paths.runnerPath = python;
    config.whisper.engine = engineId;
    config.whisper.runnerPath = python;
    config.whisper.computeDevice = QStringLiteral("auto");
    config.whisper.precision = QStringLiteral("auto");
    config.save();
    return true;
}

QString BackendCatalog::installedVersion(const QString &engineId, const QString &variantId)
{
    return readManifest(engineId, variantId).value("version").toString();
}

void BackendCatalog::applyProcessEnvironment(QProcess &process)
{
    QStringList extra;
    extra << QDir::toNativeSeparators(pythonRoot());
    extra << QDir::toNativeSeparators(QDir(pythonRoot()).filePath("Scripts"));
    extra.removeDuplicates();

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString existing = env.value("PATH");
    env.insert("PATH", existing + (existing.isEmpty() ? QString() : QLatin1String(";"))
                           + extra.join(QLatin1String(";")));
    process.setProcessEnvironment(env);
}
