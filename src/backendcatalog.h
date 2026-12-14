#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

class QProcess;

struct BackendAsset {
    QString name;
    QString url;
    QString sha256;
    qint64 size = -1;
};

struct BackendSpec {
    QString variantId;       // standard | cuda
    QString name;
    QString description;
    QString sizeHint;
    QString requirementNote;
    QString releaseRepo;
    QStringList assetPatterns;
    QList<BackendAsset> fallbackAssets;
};

// The app ships no native engine binary. There are two official transcribe.cpp
// packages: a CPU+Vulkan build and a CUDA build. Backend = how the loaded model
// runs; variant = which package is installed.
class BackendCatalog {
public:
    static QList<BackendSpec> all();
    static BackendSpec find(const QString &variantId, bool *found = nullptr);
    static QString variantLabel(const QString &variantId);
    static BackendAsset fallbackAssetNamed(const QString &fileName);

    static QString runtimeLibraryName();
    static QString runnerExecutableName();
    static QString bundledRuntimeDirectory();

    static QString installRoot();
    static QString variantDir(const QString &variantId);
    static QString runtimeDirectory(const QString &variantId);
    static QString manifestPath(const QString &variantId);
    static QJsonObject readManifest(const QString &variantId);
    static bool writeManifest(const QString &variantId, const QJsonObject &manifest);
    static bool isInstalled(const QString &variantId);
    static QStringList installedVariants();
    static bool activateVariant(const QString &variantId);
    static QString installedVersion(const QString &variantId);
    static QString executable(const QString &variantId);
    static QString runnerExecutable();

    // Resolves the CLI for a requested compute backend. "cuda" prefers the CUDA
    // package, everything else prefers the combined CPU+Vulkan package.
    static QString resolveCli(const QString &computeBackend, QString *usedVariant = nullptr);
    static QStringList variantsByPreference(const QString &computeBackend);
    static void applyProcessEnvironment(QProcess &process);
};
