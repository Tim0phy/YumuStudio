#include "modelcatalog.h"

#include "appconfig.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QUuid>

namespace {

QString catalogCacheDir()
{
    if (AppConfig::isPortableMode())
        return QDir(AppConfig::portableRoot()).filePath(QStringLiteral("engines/catalog"));
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("catalog"));
}

QList<CatalogQuant> loadQuants(QSqlDatabase &db, const QString &variant, QString *error)
{
    QList<CatalogQuant> quants;
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT quant, filename, size_bytes FROM downloads WHERE variant = ? ORDER BY size_bytes DESC"));
    query.addBindValue(variant);
    if (!query.exec()) {
        if (error) *error = query.lastError().text();
        return quants;
    }
    while (query.next()) {
        CatalogQuant quant;
        quant.name = query.value(0).toString();
        quant.filename = query.value(1).toString();
        quant.size = query.value(2).toLongLong();

        QSqlQuery headline(db);
        headline.prepare(QStringLiteral(
            "SELECT metric, err_pct FROM headline WHERE variant = ? AND quant = ? LIMIT 1"));
        headline.addBindValue(variant);
        headline.addBindValue(quant.name);
        if (headline.exec() && headline.next()) {
            const QString metric = headline.value(0).toString();
            if (metric == QLatin1String("wer") || metric == QLatin1String("cer"))
                quant.errPct = qRound(headline.value(1).toDouble());
        }

        QSqlQuery speed(db);
        speed.prepare(QStringLiteral(
            "SELECT MAX(xrt_compute) FROM speed WHERE variant = ? AND quant = ?"));
        speed.addBindValue(variant);
        speed.addBindValue(quant.name);
        if (speed.exec() && speed.next()) quant.xrt = speed.value(0).toDouble();
        quants << quant;
    }
    return quants;
}

} // namespace

QString CatalogModel::downloadUrl(const QString &quantName) const
{
    const CatalogQuant q = quant(quantName);
    if (q.filename.isEmpty() || publishedRepo.isEmpty()) return {};
    return QStringLiteral("https://huggingface.co/%1/resolve/main/%2")
        .arg(publishedRepo, q.filename);
}

CatalogQuant CatalogModel::quant(const QString &name) const
{
    for (const CatalogQuant &q : quants)
        if (q.name.compare(name, Qt::CaseInsensitive) == 0) return q;
    return {};
}

QString CatalogModel::recommendedQuant() const
{
    for (const QString &preferred : {QStringLiteral("Q8_0"), QStringLiteral("Q6_K"),
                                     QStringLiteral("Q5_K_M"), QStringLiteral("Q4_K_M"),
                                     QStringLiteral("F16"), QStringLiteral("BF16")}) {
        for (const CatalogQuant &q : quants)
            if (q.name == preferred) return preferred;
    }
    return quants.isEmpty() ? QString() : quants.first().name;
}

QString ModelCatalog::cachePath()
{
    return QDir(catalogCacheDir()).filePath(QStringLiteral("catalog.db"));
}

bool ModelCatalog::installBundledDatabase(QString *error)
{
    const QString target = cachePath();
    if (QFileInfo::exists(target) && QFileInfo(target).size() > 4096) return true;
    if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
        if (error) *error = QStringLiteral("Cannot create catalog cache directory.");
        return false;
    }
    if (!QFile::copy(QStringLiteral(":/catalog/transcribe-catalog.db"), target)) {
        if (error) *error = QStringLiteral("Cannot install bundled model catalog.");
        return false;
    }
    return true;
}

bool ModelCatalog::replaceCacheFromFile(const QString &source, QString *error)
{
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly) || !input.read(16).startsWith("SQLite format 3")) {
        if (error) *error = QStringLiteral("Downloaded catalog is not a SQLite database.");
        return false;
    }
    input.close();
    const QString target = cachePath();
    QDir().mkpath(QFileInfo(target).absolutePath());
    if (!QFile::remove(target) && QFileInfo::exists(target)) {
        if (error) *error = QStringLiteral("Cannot replace the cached model catalog.");
        return false;
    }
    if (!QFile::copy(source, target)) {
        if (error) *error = QStringLiteral("Cannot install the new model catalog.");
        return false;
    }
    return true;
}

QList<CatalogModel> ModelCatalog::models(QString *error)
{
    QList<CatalogModel> result;
    if (error) error->clear();
    if (!installBundledDatabase(error)) return result;

    const QString connection = QStringLiteral("catalog_%1")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(cachePath());
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        if (!db.open()) {
            if (error) *error = QObject::tr("Cannot open the model catalog: %1").arg(db.lastError().text());
            db = QSqlDatabase();
            QSqlDatabase::removeDatabase(connection);
            return result;
        }

        QSqlQuery query(db);
        if (!query.exec(QStringLiteral(
                "SELECT m.variant, m.family, m.display_name, m.published_repo, "
                "m.long_form_strategy, m.max_audio_s, m.max_output_tokens, c_details.details_json "
                "FROM models m "
                "JOIN capabilities c ON c.variant = m.variant AND c.capability = 'transcribe' AND c.supported = 1 "
                "LEFT JOIN capabilities c_details ON c_details.variant = m.variant AND c_details.capability = 'timestamps' "
                "WHERE m.published_repo IS NOT NULL AND m.published_repo <> '' "
                "ORDER BY m.display_name COLLATE NOCASE"))) {
            if (error) *error = query.lastError().text();
        } else {
            while (query.next()) {
                CatalogModel model;
                model.variant = query.value(0).toString();
                model.family = query.value(1).toString();
                model.displayName = query.value(2).toString();
                model.publishedRepo = query.value(3).toString();
                model.longFormStrategy = query.value(4).toString();
                model.supportsLongForm = model.longFormStrategy == QLatin1String("chunked-unbounded");
                model.maxAudioSeconds = query.value(5).isNull() ? -1.0 : query.value(5).toDouble();
                model.maxOutputTokens = query.value(6).toInt();

                const QJsonObject timestampDetails =
                    QJsonDocument::fromJson(query.value(7).toString().toUtf8()).object();
                model.supportsTimestamps = timestampDetails.value(QStringLiteral("supported")).toBool();
                if (!timestampDetails.value(QStringLiteral("granularities")).toArray().isEmpty())
                    model.supportsTimestamps = true;

                QSqlQuery languageQuery(db);
                languageQuery.prepare(QStringLiteral(
                    "SELECT lang FROM model_languages WHERE variant = ? ORDER BY lang"));
                languageQuery.addBindValue(model.variant);
                if (languageQuery.exec())
                    while (languageQuery.next()) model.languages << languageQuery.value(0).toString();

                QSqlQuery aliasQuery(db);
                aliasQuery.prepare(QStringLiteral(
                    "SELECT alias, canonical FROM language_aliases WHERE variant = ?"));
                aliasQuery.addBindValue(model.variant);
                if (aliasQuery.exec())
                    while (aliasQuery.next())
                        model.languageAliases.insert(aliasQuery.value(0).toString(),
                                                     aliasQuery.value(1).toString());

                QSqlQuery capabilityQuery(db);
                capabilityQuery.prepare(QStringLiteral(
                    "SELECT capability, supported FROM capabilities WHERE variant = ?"));
                capabilityQuery.addBindValue(model.variant);
                if (capabilityQuery.exec()) {
                    while (capabilityQuery.next()) {
                        const QString capability = capabilityQuery.value(0).toString();
                        const bool supported = capabilityQuery.value(1).toInt() != 0;
                        if (capability == QLatin1String("translate")) model.supportsTranslate = supported;
                        else if (capability == QLatin1String("lang_detect"))
                            model.supportsLanguageDetect = supported;
                    }
                }

                model.quants = loadQuants(db, model.variant, error);
                if (!model.quants.isEmpty()) result << model;
            }
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);

    if (result.isEmpty() && error && error->isEmpty())
        *error = QStringLiteral("The model catalog contains no usable ASR models.");
    return result;
}

CatalogModel ModelCatalog::find(const QString &variant, QString *error)
{
    for (const CatalogModel &model : models(error))
        if (model.variant == variant) return model;
    return {};
}

// Translate via the shared "Runtime" catalog context so these names follow the
// UI language instead of always showing Chinese.
static QString trq(const char *source)
{
    return QCoreApplication::translate("Runtime", source);
}

QStringList ModelCatalog::supportedLanguageCodes(const CatalogModel &model)
{
    QStringList codes = model.languages;
    codes.removeDuplicates();
    codes.sort();
    return codes;
}

QString ModelCatalog::languageDisplayName(const QString &code)
{
    const QString normalized = code.trimmed().toLower();
    if (normalized.isEmpty()) return {};

    // Hand-picked overrides: the app's own language, plus codes Qt does not know.
    if (normalized == QLatin1String("auto")) return trq("自動檢測");
    if (normalized == QLatin1String("zh")) return trq("中文（普通話）");
    if (normalized == QLatin1String("yue")) return trq("廣東話");
    if (normalized == QLatin1String("en")) return QStringLiteral("English");
    if (normalized == QLatin1String("es")) return QStringLiteral("Español");
    if (normalized == QLatin1String("jw")) return QStringLiteral("Basa Jawa"); // legacy ISO code for Javanese
    if (normalized == QLatin1String("sco")) return QStringLiteral("Scots");   // not in QLocale
    if (normalized == QLatin1String("war")) return QStringLiteral("Waray");   // not in QLocale

    // Generic path: ask Qt for the endonym (native name), honouring the territory
    // when the code carries one (e.g. "pt-PT" -> "português europeu").
    const int dash = normalized.indexOf(QLatin1Char('-'));
    const QString langCode = dash < 0 ? normalized : normalized.left(dash);
    const QLocale::Language language = QLocale::codeToLanguage(langCode);
    if (language == QLocale::AnyLanguage)
        return QStringLiteral("Language (%1)").arg(normalized.toUpper());
    QLocale locale(language);
    if (dash >= 0) {
        const QLocale::Territory territory = QLocale::codeToTerritory(normalized.mid(dash + 1).toUpper());
        if (territory != QLocale::AnyTerritory)
            locale = QLocale(language, territory);
    }
    const QString name = locale.nativeLanguageName();
    return name.isEmpty() ? QStringLiteral("Language (%1)").arg(normalized.toUpper()) : name;
}
