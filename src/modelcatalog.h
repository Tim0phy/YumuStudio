#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

struct CatalogQuant {
    QString name;
    QString filename;
    qint64 size = -1;
    int errPct = -1;          // -1 = no headline value for this quant
    double xrt = 0.0;         // compute xRT from any published CPU/GPU row
};

struct CatalogModel {
    QString variant;
    QString family;
    QString displayName;
    QString publishedRepo;
    QStringList languages;
    QHash<QString, QString> languageAliases;
    bool supportsTimestamps = false;
    bool supportsTranslate = false;
    bool supportsLanguageDetect = false;
    bool supportsLongForm = false;
    QString longFormStrategy;
    double maxAudioSeconds = -1.0;
    int maxOutputTokens = 0;
    QList<CatalogQuant> quants;

    QString downloadUrl(const QString &quant) const;
    CatalogQuant quant(const QString &name) const;
    QString recommendedQuant() const;
};

// Read-only view over the official transcribe.cpp catalog.db. The database is
// bundled in resources and copied to a writable cache on first use so QSQLITE
// can open it; refreshing the cache never happens in place.
class ModelCatalog {
public:
    static QList<CatalogModel> models(QString *error = nullptr);
    static CatalogModel find(const QString &variant, QString *error = nullptr);
    static QString cachePath();
    static bool installBundledDatabase(QString *error = nullptr);
    static bool replaceCacheFromFile(const QString &source, QString *error = nullptr);

    static QStringList supportedLanguageCodes(const CatalogModel &model);
    static QString languageDisplayName(const QString &code);
};
