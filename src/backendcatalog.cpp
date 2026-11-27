#include "backendcatalog.h"

#include "appconfig.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>

namespace {

const QString kEngineId = QStringLiteral("transcribe.cpp");

BackendSpec standardSpec()
{
    BackendSpec spec;
    spec.variantId = QStringLiteral("standard");
    spec.name = QObject::tr("transcribe.cpp · CPU + Vulkan");
    spec.description = QObject::tr("Official package for CPU and Vulkan GPUs. Automatically uses a supported GPU and falls back to CPU.");
    spec.sizeHint = QObject::tr("~18 MB");
    spec.requirementNote = QObject::tr("No extra runtime. Vulkan falls back to CPU when no driver is available.");
    spec.releaseRepo = QStringLiteral("handy-computer/transcribe.cpp");
    spec.assetPatterns = {QStringLiteral("^transcribe-native-.*windows-x86_64-cpu-vulkan\\.tar\\.gz$")};
    spec.fallbackAssets = {
        {QStringLiteral("transcribe-native-0.5.1-windows-x86_64-cpu-vulkan.tar.gz"),
         QStringLiteral("https://github.com/handy-computer/transcribe.cpp/releases/download/v0.5.1/transcribe-native-0.5.1-windows-x86_64-cpu-vulkan.tar.gz"),
         QStringLiteral("166c38a7f65bed1ee2d6e7b688e7e99da3092469e185ecb1edd618231164bf86"),
         17824610}
    };
    return spec;
}

BackendSpec cudaSpec()
{
    BackendSpec spec;
    spec.variantId = QStringLiteral("cuda");
    spec.name = QObject::tr("transcribe.cpp · NVIDIA CUDA");
    spec.description = QObject::tr("Official CUDA package with the required runtime libraries for supported NVIDIA GPUs.");
    spec.sizeHint = QObject::tr("~250 MB");
    spec.requirementNote = QObject::tr("Requires an NVIDIA GPU and a CUDA 12-capable driver.");
    spec.releaseRepo = QStringLiteral("handy-computer/transcribe.cpp");
    spec.assetPatterns = {QStringLiteral("^transcribe-native-.*windows-x86_64-cuda\\.tar\\.gz$")};
    spec.fallbackAssets = {
        {QStringLiteral("transcribe-native-0.5.1-windows-x86_64-cuda.tar.gz"),
         QStringLiteral("https://github.com/handy-computer/transcribe.cpp/releases/download/v0.5.1/transcribe-native-0.5.1-windows-x86_64-cuda.tar.gz"),
         QStringLiteral("e931527458896eeae44c04101c92d9fe87afac3b64902a0640fbbdec7a2dac9e"),
         260344455}
    };
    return spec;
}

} // namespace

QList<BackendSpec> BackendCatalog::all()
{
    return {standardSpec(), cudaSpec()};
}

BackendSpec BackendCatalog::find(const QString &variantId, bool *found)
{
    for (const BackendSpec &spec : all()) {
        if (spec.variantId.compare(variantId, Qt::CaseInsensitive) == 0) {
            if (found) *found = true;
            return spec;
        }
    }
    if (found) *found = false;
    return {};
}

QString BackendCatalog::runnerExecutable()
{
    const QString configured = AppConfig::instance().paths.transcribeCliPath.trimmed();
    if (!configured.isEmpty() && QFileInfo(configured).isFile()) return QDir::cleanPath(configured);
    const QString appDir = QCoreApplication::applicationDirPath();
    for (const QString &candidate : {QDir(appDir).filePath(QStringLiteral("yumu-transcribe.exe")),
                                     QDir(appDir).filePath(QStringLiteral("bin/yumu-transcribe.exe"))}) {
        if (QFileInfo(candidate).isFile()) return QDir::cleanPath(candidate);
    }
    return {};
}

QString BackendCatalog::variantLabel(const QString &variantId)
{
    bool found = false;
    const BackendSpec spec = find(variantId, &found);
    return found ? spec.name : variantId;
}

BackendAsset BackendCatalog::fallbackAssetNamed(const QString &fileName)
{
    for (const BackendSpec &spec : all()) {
        for (const BackendAsset &asset : spec.fallbackAssets)
            if (asset.name == fileName) return asset;
    }
    return {};
}

QString BackendCatalog::installRoot()
{
    const QString configured = AppConfig::instance().paths.engineRoot.trimmed();
    if (!configured.isEmpty()) return configured;
    if (AppConfig::isPortableMode())
        return QDir(AppConfig::portableRoot()).filePath(QStringLiteral("engines"));
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("engines"));
}

QString BackendCatalog::variantDir(const QString &variantId)
{
    return QDir(installRoot()).filePath(kEngineId + QLatin1Char('/') + variantId);
}

QString BackendCatalog::runtimeDirectory(const QString &variantId)
{
    const QString stored = readManifest(variantId).value(QStringLiteral("runtimeDir")).toString();
    if (stored.isEmpty()) return variantDir(variantId);
    if (QFileInfo(stored).isAbsolute()) return QDir::cleanPath(stored);
    return QDir::cleanPath(QDir(variantDir(variantId)).filePath(stored));
}

QString BackendCatalog::manifestPath(const QString &variantId)
{
    return QDir(variantDir(variantId)).filePath(QStringLiteral("install.json"));
}

QJsonObject BackendCatalog::readManifest(const QString &variantId)
{
    QFile file(manifestPath(variantId));
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool BackendCatalog::writeManifest(const QString &variantId, const QJsonObject &manifest)
{
    QDir().mkpath(variantDir(variantId));
    QFile file(manifestPath(variantId));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    file.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
    return file.error() == QFileDevice::NoError;
}

bool BackendCatalog::isInstalled(const QString &variantId)
{
    const QJsonObject manifest = readManifest(variantId);
    return manifest.value(QStringLiteral("complete")).toBool()
        && !executable(variantId).isEmpty() && !runnerExecutable().isEmpty();
}

QStringList BackendCatalog::installedVariants()
{
    QStringList result;
    for (const BackendSpec &spec : all())
        if (isInstalled(spec.variantId)) result << spec.variantId;
    return result;
}

bool BackendCatalog::activateVariant(const QString &variantId)
{
    bool found = false;
    find(variantId, &found);
    if (!found || !isInstalled(variantId)) return false;
    const QString cli = runnerExecutable();
    if (cli.isEmpty()) return false;
    auto &config = AppConfig::instance();
    config.paths.engineRoot = installRoot();
    config.paths.transcribeCliPath = cli;
    config.transcription.computeDevice = variantId == QLatin1String("cuda")
        ? QStringLiteral("cuda") : QStringLiteral("auto");
    config.save();
    return true;
}

QString BackendCatalog::installedVersion(const QString &variantId)
{
    return readManifest(variantId).value(QStringLiteral("version")).toString();
}

QString BackendCatalog::executable(const QString &variantId)
{
    bool found = false;
    find(variantId, &found);
    if (!found) return {};
    const QString stored = readManifest(variantId).value(QStringLiteral("library")).toString();
    if (!stored.isEmpty()) {
        const QString library = QFileInfo(stored).isAbsolute()
            ? stored : QDir(variantDir(variantId)).filePath(stored);
        if (QFileInfo(library).isFile()) return QDir::cleanPath(library);
    }
    const QString dll = QDir(variantDir(variantId)).filePath(QStringLiteral("transcribe.dll"));
    return QFileInfo(dll).isFile() ? QDir::cleanPath(dll) : QString();
}

QStringList BackendCatalog::variantsByPreference(const QString &computeBackend)
{
    QStringList result;
    if (computeBackend.compare(QLatin1String("cuda"), Qt::CaseInsensitive) == 0) {
        result << QStringLiteral("cuda") << QStringLiteral("standard");
    } else {
        result << QStringLiteral("standard") << QStringLiteral("cuda");
    }
    return result;
}

QString BackendCatalog::resolveCli(const QString &computeBackend, QString *usedVariant)
{
    const QString runner = runnerExecutable();
    if (runner.isEmpty()) {
        if (usedVariant) usedVariant->clear();
        return {};
    }
    for (const QString &variant : variantsByPreference(computeBackend)) {
        if (!isInstalled(variant)) continue;
        if (usedVariant) *usedVariant = variant;
        return runner;
    }
    if (usedVariant) usedVariant->clear();
    return {};
}

void BackendCatalog::applyProcessEnvironment(QProcess &process)
{
    QProcessEnvironment env = process.processEnvironment();
    if (env.isEmpty()) env = QProcessEnvironment::systemEnvironment();
    QStringList paths;
    for (const QString &variant : installedVariants()) {
        const QString dir = runtimeDirectory(variant);
        if (QFileInfo(dir).isDir()) paths << dir;
        const QString binDir = QDir(dir).filePath(QStringLiteral("bin"));
        if (QFileInfo(binDir).isDir()) paths << binDir;
    }
    paths.removeDuplicates();
    if (!paths.isEmpty()) {
        const QString oldPath = env.value(QStringLiteral("PATH"));
        env.insert(QStringLiteral("PATH"), paths.join(QLatin1Char(';'))
                   + (oldPath.isEmpty() ? QString() : QLatin1Char(';') + oldPath));
    }
    process.setProcessEnvironment(env);
}
