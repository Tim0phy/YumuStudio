// Thin, process-isolated bridge between Yumu Studio and the official
// transcribe.cpp C API. Keeping this in a small executable means a GPU driver
// or model crash cannot take down the editor, and the application itself is
// never linked to a pre-1.0 native ABI.
#include "audiosegmenter.h"

#include "transcribe.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QTextStream>

#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

QString runtimeLibraryFileName()
{
#ifdef Q_OS_WIN
    return QStringLiteral("transcribe.dll");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("libtranscribe.dylib");
#else
    return QStringLiteral("libtranscribe.so");
#endif
}

using StatusStringFn = const char *(*)(int);
using InitBackendsFn = transcribe_status (*)(const char *);
using LoadParamsInitFn = void (*)(transcribe_model_load_params *);
using LoadFileFn = transcribe_status (*)(const char *, const transcribe_model_load_params *,
                                         transcribe_model **);
using ModelFreeFn = void (*)(transcribe_model *);
using SessionParamsInitFn = void (*)(transcribe_session_params *);
using SessionInitFn = transcribe_status (*)(transcribe_model *, const transcribe_session_params *,
                                            transcribe_session **);
using SessionFreeFn = void (*)(transcribe_session *);
using RunParamsInitFn = void (*)(transcribe_run_params *);
using RunFn = transcribe_status (*)(transcribe_session *, const float *, int,
                                    const transcribe_run_params *);
using FullTextFn = const char *(*)(const transcribe_session *);
using TimestampKindFn = transcribe_timestamp_kind (*)(const transcribe_session *);
using SegmentCountFn = int (*)(const transcribe_session *);
using SegmentInitFn = void (*)(transcribe_segment *);
using GetSegmentFn = transcribe_status (*)(const transcribe_session *, int, transcribe_segment *);
using WasTruncatedFn = bool (*)(const transcribe_session *);

struct Api {
    QLibrary library;
    StatusStringFn statusString = nullptr;
    InitBackendsFn initBackends = nullptr;
    LoadParamsInitFn loadParamsInit = nullptr;
    LoadFileFn loadFile = nullptr;
    ModelFreeFn modelFree = nullptr;
    SessionParamsInitFn sessionParamsInit = nullptr;
    SessionInitFn sessionInit = nullptr;
    SessionFreeFn sessionFree = nullptr;
    RunParamsInitFn runParamsInit = nullptr;
    RunFn run = nullptr;
    FullTextFn fullText = nullptr;
    TimestampKindFn timestampKind = nullptr;
    SegmentCountFn segmentCount = nullptr;
    SegmentInitFn segmentInit = nullptr;
    GetSegmentFn getSegment = nullptr;
    WasTruncatedFn wasTruncated = nullptr;

    template <typename T>
    bool bind(const char *name, T *slot)
    {
        *slot = reinterpret_cast<T>(library.resolve(name));
        return *slot != nullptr;
    }

    bool load(const QString &runtimeDir, QString *error)
    {
        const QString libName = runtimeLibraryFileName();
        const QString libPath = QDir(runtimeDir).filePath(libName);
        if (!QFileInfo(libPath).isFile()) {
            *error = QStringLiteral("%1 not found in %2").arg(libName, runtimeDir);
            return false;
        }
#ifdef Q_OS_WIN
        SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_USER_DIRS);
        AddDllDirectory(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(runtimeDir).utf16()));
#endif
        library.setFileName(libPath);
        if (!library.load()) {
            *error = library.errorString();
            return false;
        }
        const bool ok = bind("transcribe_status_string", &statusString)
            && bind("transcribe_init_backends", &initBackends)
            && bind("transcribe_model_load_params_init", &loadParamsInit)
            && bind("transcribe_model_load_file", &loadFile)
            && bind("transcribe_model_free", &modelFree)
            && bind("transcribe_session_params_init", &sessionParamsInit)
            && bind("transcribe_session_init", &sessionInit)
            && bind("transcribe_session_free", &sessionFree)
            && bind("transcribe_run_params_init", &runParamsInit)
            && bind("transcribe_run", &run)
            && bind("transcribe_full_text", &fullText)
            && bind("transcribe_returned_timestamp_kind", &timestampKind)
            && bind("transcribe_n_segments", &segmentCount)
            && bind("transcribe_segment_init", &segmentInit)
            && bind("transcribe_get_segment", &getSegment)
            && bind("transcribe_was_truncated", &wasTruncated);
        if (!ok) {
            *error = QStringLiteral("The runtime is missing a required transcribe.cpp ABI symbol.");
            return false;
        }
        const transcribe_status status = initBackends(runtimeDir.toUtf8().constData());
        if (status != TRANSCRIBE_OK) {
            *error = QStringLiteral("Cannot initialize transcribe.cpp backends: %1")
                         .arg(QString::fromUtf8(statusString(status)));
            return false;
        }
        return true;
    }
};

QString statusText(const Api &api, transcribe_status status)
{
    return QString::fromUtf8(api.statusString ? api.statusString(status)
                                              : "unknown transcribe.cpp error");
}

QStringList readBatch(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    QStringList files;
    for (const QByteArray &line : file.readAll().split('\n')) {
        const QString path = QString::fromUtf8(line).trimmed();
        if (!path.isEmpty()) files << path;
    }
    return files;
}

std::vector<QByteArray> readVocabulary(const QString &path)
{
    std::vector<QByteArray> terms;
    if (path.isEmpty()) return terms;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return terms;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    for (const QJsonValue &value : document.array()) {
        const QJsonObject item = value.toObject();
        QString term = item.value(QStringLiteral("replacement")).toString().trimmed();
        if (term.isEmpty()) term = item.value(QStringLiteral("term")).toString().trimmed();
        if (!term.isEmpty()) terms.push_back(term.toUtf8());
    }
    return terms;
}

void writeJson(const QJsonObject &object)
{
    QTextStream out(stdout);
    out.setEncoding(QStringConverter::Utf8);
    out << QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)) << '\n';
    out.flush();
}

void writeError(const QString &file, const QString &message)
{
    QJsonObject object;
    object.insert(QStringLiteral("file"), file);
    object.insert(QStringLiteral("text"), QString());
    object.insert(QStringLiteral("error"), message);
    writeJson(object);
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("yumu-transcribe"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Yumu Studio transcribe.cpp bridge"));
    parser.addHelpOption();
    parser.addOption({QStringLiteral("runtime-dir"), QStringLiteral("Runtime directory containing the transcribe.cpp shared library."), QStringLiteral("dir")});
    parser.addOption({QStringList{QStringLiteral("m"), QStringLiteral("model")}, QStringLiteral("GGUF model."), QStringLiteral("path")});
    parser.addOption({QStringLiteral("batch"), QStringLiteral("Text file containing one WAV path per line."), QStringLiteral("path")});
    parser.addOption({QStringLiteral("batch-jsonl"), QStringLiteral("Emit one JSON object per input.")});
    parser.addOption({QStringLiteral("backend"), QStringLiteral("auto, cpu, metal, vulkan or cuda."), QStringLiteral("name"), QStringLiteral("auto")});
    parser.addOption({QStringLiteral("language"), QStringLiteral("Language hint."), QStringLiteral("code")});
    parser.addOption({QStringLiteral("threads"), QStringLiteral("CPU threads (0 = library default)."), QStringLiteral("n"), QStringLiteral("0")});
    parser.addOption({QStringLiteral("translate"), QStringLiteral("Translate speech to English.")});
    parser.addOption({QStringLiteral("prompt"), QStringLiteral("Free-text context prompt."), QStringLiteral("text")});
    parser.addOption({QStringLiteral("vocabulary-file"), QStringLiteral("Glossary JSON."), QStringLiteral("path")});
    parser.addOption({QStringLiteral("timestamps"), QStringLiteral("Timestamp policy (auto is used)."), QStringLiteral("mode"), QStringLiteral("auto")});
    parser.process(app);

    const QString runtimeDir = parser.value(QStringLiteral("runtime-dir"));
    const QString modelPath = parser.value(QStringLiteral("model"));
    const QString batchPath = parser.value(QStringLiteral("batch"));
    if (runtimeDir.isEmpty() || modelPath.isEmpty() || batchPath.isEmpty()) {
        QTextStream(stderr) << "usage: yumu-transcribe --runtime-dir DIR -m MODEL --batch FILE\n";
        return 2;
    }

    Api api;
    QString loadError;
    if (!api.load(runtimeDir, &loadError)) {
        QTextStream(stderr) << loadError << '\n';
        return 3;
    }

    transcribe_model_load_params loadParams;
    api.loadParamsInit(&loadParams);
    if (parser.value(QStringLiteral("backend")) == QLatin1String("cpu"))
        loadParams.backend = TRANSCRIBE_BACKEND_CPU;
    else if (parser.value(QStringLiteral("backend")) == QLatin1String("metal"))
        loadParams.backend = TRANSCRIBE_BACKEND_METAL;
    else if (parser.value(QStringLiteral("backend")) == QLatin1String("vulkan"))
        loadParams.backend = TRANSCRIBE_BACKEND_VULKAN;
    else if (parser.value(QStringLiteral("backend")) == QLatin1String("cuda"))
        loadParams.backend = TRANSCRIBE_BACKEND_CUDA;
    else
        loadParams.backend = TRANSCRIBE_BACKEND_AUTO;

    transcribe_model *model = nullptr;
    transcribe_status status = api.loadFile(modelPath.toUtf8().constData(), &loadParams, &model);
    if (status != TRANSCRIBE_OK || !model) {
        QTextStream(stderr) << "model load: " << statusText(api, status) << '\n';
        return 4;
    }

    transcribe_session_params sessionParams;
    api.sessionParamsInit(&sessionParams);
    bool threadsOk = false;
    const int threads = parser.value(QStringLiteral("threads")).toInt(&threadsOk);
    if (threadsOk && threads > 0) sessionParams.n_threads = threads;

    transcribe_session *session = nullptr;
    status = api.sessionInit(model, &sessionParams, &session);
    if (status != TRANSCRIBE_OK || !session) {
        QTextStream(stderr) << "session init: " << statusText(api, status) << '\n';
        api.modelFree(model);
        return 5;
    }

    transcribe_run_params runParams;
    api.runParamsInit(&runParams);
    runParams.timestamps = TRANSCRIBE_TIMESTAMPS_AUTO;
    if (parser.isSet(QStringLiteral("translate"))) runParams.task = TRANSCRIBE_TASK_TRANSLATE;

    const QByteArray language = parser.value(QStringLiteral("language")).toUtf8();
    if (!language.isEmpty() && language != "auto") runParams.language = language.constData();
    const QByteArray prompt = parser.value(QStringLiteral("prompt")).toUtf8();
    if (!prompt.isEmpty()) runParams.prompt = prompt.constData();

    std::vector<QByteArray> vocabulary = readVocabulary(parser.value(QStringLiteral("vocabulary-file")));
    std::vector<const char *> vocabularyPtrs;
    vocabularyPtrs.reserve(vocabulary.size());
    for (const QByteArray &term : vocabulary) vocabularyPtrs.push_back(term.constData());
    if (!vocabularyPtrs.empty()) {
        runParams.vocabulary = vocabularyPtrs.data();
        runParams.n_vocabulary = int(vocabularyPtrs.size());
    }

    const QStringList files = readBatch(batchPath);
    if (files.isEmpty()) {
        QTextStream(stderr) << "batch is empty or unreadable\n";
        api.sessionFree(session);
        api.modelFree(model);
        return 6;
    }

    int failures = 0;
    for (const QString &file : files) {
        QVector<float> samples;
        int sampleRate = 0;
        QString wavError;
        if (!AudioSegmenter::readWav16Mono(file, &samples, &sampleRate, &wavError)) {
            writeError(file, wavError);
            ++failures;
            continue;
        }

        status = api.run(session, samples.constData(), int(samples.size()), &runParams);
        const bool partial = status == TRANSCRIBE_ERR_OUTPUT_TRUNCATED
            || status == TRANSCRIBE_ERR_OUTPUT_REPETITION
            || status == TRANSCRIBE_ERR_ABORTED;
        QJsonObject object;
        object.insert(QStringLiteral("file"), file);
        if (status == TRANSCRIBE_OK || partial) {
            const char *text = api.fullText(session);
            object.insert(QStringLiteral("text"), QString::fromUtf8(text ? text : ""));

            QJsonArray segments;
            const transcribe_timestamp_kind kind = api.timestampKind(session);
            const int count = api.segmentCount(session);
            if (kind != TRANSCRIBE_TIMESTAMPS_NONE && count > 0) {
                for (int i = 0; i < count; ++i) {
                    transcribe_segment segment;
                    api.segmentInit(&segment);
                    if (api.getSegment(session, i, &segment) != TRANSCRIBE_OK) continue;
                    QJsonObject row;
                    row.insert(QStringLiteral("t0_ms"), double(segment.t0_ms));
                    row.insert(QStringLiteral("t1_ms"), double(segment.t1_ms));
                    row.insert(QStringLiteral("text"), QString::fromUtf8(segment.text ? segment.text : ""));
                    segments.append(row);
                }
            }
            if (!segments.isEmpty()) object.insert(QStringLiteral("segments"), segments);
        }
        if (status != TRANSCRIBE_OK) {
            object.insert(QStringLiteral("error"), statusText(api, status));
            if (!partial) ++failures;
        }
        writeJson(object);
    }

    api.sessionFree(session);
    api.modelFree(model);
    return failures == 0 ? 0 : 7;
}
