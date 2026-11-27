#pragma once
#include <QJsonObject>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

class QProcess;

// One installable runtime. Yumu ships a single transcribe.cpp build (CPU +
// Vulkan); every supported model is a separately downloaded GGUF file.
struct BackendSpec {
    QString engineId;
    QString variantId;
    QString name;
    QString description;
    QString sizeHint;
    QString requirementNote;
    QString version;

    // Direct, hash-pinned wheels installed into the shared private Python.
    QStringList pipPackages;
    QHash<QString, QString> pipPackageHashes;
};

class BackendCatalog {
public:
    static QList<BackendSpec> all();
    static QList<BackendSpec> forEngine(const QString &engineId);
    static BackendSpec find(const QString &engineId, const QString &variantId, bool *found = nullptr);
    static QString variantLabel(const QString &variantId);

    // Layout ------------------------------------------------------------------
    static QString installRoot();
    static QString variantDir(const QString &engineId, const QString &variantId);
    static QString manifestPath(const QString &engineId, const QString &variantId);
    static QString pythonRoot();
    static QString pythonExecutable();
    static QString pythonSitePackages();
    static bool isPythonRuntimeReady();

    // Install state -----------------------------------------------------------
    static QJsonObject readManifest(const QString &engineId, const QString &variantId);
    static bool writeManifest(const QString &engineId, const QString &variantId, const QJsonObject &manifest);
    static bool isInstalled(const QString &engineId, const QString &variantId);
    static bool activateVariant(const QString &engineId, const QString &variantId);
    static QString installedVersion(const QString &engineId, const QString &variantId);

    // Runtime -----------------------------------------------------------------
    static void applyProcessEnvironment(QProcess &process);
};
