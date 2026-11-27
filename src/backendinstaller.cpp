#include "backendinstaller.h"
#include "archiveutil.h"
#include "backendcatalog.h"
#include "downloadjob.h"
#include "securitypolicy.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>
#include <QDateTime>


static const char *kEmbeddablePythonUrl =
    "https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip";
// SECURITY: update this SHA-256 whenever the Python embeddable URL is bumped.
// The installer refuses to download the embeddable package when this is empty
// to prevent installation of an unverified runtime.
static const char *kEmbeddablePythonSha256 =
    "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3";
// SECURITY: get-pip.py must be fetched from an immutable, commit-addressed URL.
// https://bootstrap.pypa.io/get-pip.py is a ROLLING "latest" URL whose body
// changes on every pip release while keeping its byte length, so a hash pinned
// against it silently goes stale and every install fails verification until the
// pin is refreshed. Addressing the pypa/get-pip commit makes the URL and the
// hash agree by construction: commit af54dfe7 ("Update to 26.2.1") contains
// public/get-pip.py at exactly 2230488 bytes, pip 26.2.1 embedded.
// To bump pip: pick the new commit from
// https://github.com/pypa/get-pip/commits/main/public/get-pip.py, download
// public/get-pip.py from it, and update both the URL and the hash below.
static const char *kGetPipUrl =
    "https://raw.githubusercontent.com/pypa/get-pip/"
    "af54dfe793b24685f8dc4ebba0630d9f2d77653c/public/get-pip.py";
// bootstrap.pypa.io serves these exact bytes while 26.2.1 remains current, so it
// is kept as a secondary mirror. It is NOT primary: once PyPA rotates, it stops
// matching the hash and the download fails loudly, which is the intended signal.
static const char *kGetPipMirrorUrl = "https://bootstrap.pypa.io/get-pip.py";
static const char *kGetPipSha256 = "fb24e693bab954209a063d90953621412ccad4a500905a726286e038f508ddf6";


// ---------------------------------------------------------------------------
// helpers shared with sessions
// ---------------------------------------------------------------------------
static bool isSafeArchiveName(const QString &member) {
    return ArchiveUtil::isSafeMemberName(member);
}

// R-03: ZIP/tar slip guard: any listing that contains a traversal or absolute
// path is rejected by the caller before extraction.

// R-06: only permit known installer programs. Prevents a corrupted task queue
// or future code path from launching an arbitrary executable.
static bool isAllowedInstallerCommand(const QString &command) {
    if (command.isEmpty()) return false;
    const QString lower = command.toLower();
    const QStringList allowed = {
        QStringLiteral("tar"),
        QStringLiteral("powershell"),
        QStringLiteral("powershell.exe"),
        QStringLiteral("pwsh"),
        QStringLiteral("pwsh.exe"),
    };
    for (const QString &a : allowed)
        if (lower == a || lower.endsWith(QLatin1String("/") + a) || lower.endsWith(QLatin1String("\\") + a))
            return true;
    // Python runtime executable inside the private engines/ tree.
    if (lower.endsWith(QLatin1String("/python.exe")) || lower.endsWith(QLatin1String("\\python.exe")))
        return true;
    return false;
}

// ---------------------------------------------------------------------------
// InstallSession – one independent installation task (isolated command line)
// ---------------------------------------------------------------------------

class BackendInstaller::Session : public QObject {
public:
    enum class TaskType { Download, Extract, RunProcess,
                          PatchPython, PipInstall, CopyRunner, Finalize,
                          // Probes the interpreter for pip as a queue step: the
                          // check spawns python.exe and must not run while the
                          // queue is being built on the UI thread.
                          ProbePip };
    struct Task {
        TaskType type;
        QString label;
        int weight = 1;
        QString url;
        QList<DownloadJob::Source> sources;
        QString filePath;
        QString targetDir;
        bool isTar = false;
        QString command;
        QStringList arguments;
        QString workingDir;
        bool expectZeroExit = true;
        int retryCount = 0;
        int maxRetries = 0;
    };

    Session(BackendInstaller *host, const QString &engineId, const QString &variantId)
        : QObject(host), m_host(host), m_engineId(engineId), m_variantId(variantId)
    {
    }

    QString engineId() const { return m_engineId; }
    QString variantId() const { return m_variantId; }
    bool needsPython() const { return true; }
    bool isBusy() const { return m_busy; }

    void start() {
        m_busy = true;
        beginInstall(m_engineId, m_variantId);
    }

    void cancelSession() {
        if (m_downloadJob && m_downloadJob->isRunning()) m_downloadJob->cancel();
        if (m_process) {
            // Kill without waiting: the previous waitForFinished(3000) froze
            // the UI thread on cancel. Every launch site already wires a
            // finished handler that clears m_process, so letting the killed
            // child settle asynchronously is safe.
            QProcess *proc = m_process;
            proc->kill();
            connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                    proc, &QProcess::deleteLater);
            m_process = nullptr;
        }
        if (m_busy) fail(tr("使用者已取消安裝。"));
    }

private:
    void emitLog(const QString &line) {
        if (m_host)
            emit m_host->logLineDetailed(m_engineId, m_variantId, line);
    }
    void emitProgress(int pct, const QString &stage) {
        if (m_host)
            emit m_host->progressDetailed(m_engineId, m_variantId, pct, stage);
    }

    void beginInstall(const QString &engineId, const QString &variantId);
    void appendPythonTasks(const QString &engineId, const QString &variantId);
    void prependPipBootstrapTasks();
    void runNext();
    void startExtraction(const Task &task);
    void fail(const QString &message);
    void complete(const QJsonObject &manifest);
    void recomputeTotalWeight();
    void updateProgress();
    // Wire stdout/stderr capture for a child process, accumulating into
    // m_recentOutput and replaying to the log. Used by tar/cmake/pip stages.
    void connectProcessOutput(QProcess *proc, int bufferSize, bool trimLog = true);

    BackendInstaller *m_host = nullptr;
    QString m_engineId;
    QString m_variantId;
    bool m_busy = false;

    QList<Task> m_queue;
    int m_doneWeight = 0;
    int m_totalWeight = 0;
    DownloadJob *m_downloadJob = nullptr;
    QJsonObject m_manifest;

    QProcess *m_process = nullptr;

    QString m_currentDownloadLabel;
    qint64 m_currentDownloadTotal = 0;
    qint64 m_currentDownloadReceived = 0;
    int m_currentTaskWeight = 0;
    bool m_downloadCounted = false;
    QString m_recentOutput;
    // Maps a wheel URL to the verified local file path downloaded earlier.
    QHash<QString, QString> m_wheelPathMap;

};

void BackendInstaller::Session::beginInstall(const QString &engineId, const QString &variantId)
{
    m_engineId = engineId;
    m_variantId = variantId;
    m_doneWeight = 0;
    m_totalWeight = 0;
    m_manifest = QJsonObject();
    m_queue.clear();

    const QString stage = BackendCatalog::variantDir(engineId, variantId);
    QDir().mkpath(stage);
    QDir(stage).mkpath(".staging");
    QDirIterator it(stage, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (it.fileName() == ".staging") continue;
        if (it.fileInfo().isDir()) QDir(path).removeRecursively();
        else QFile::remove(path);
    }

    bool found = false;
    const BackendSpec spec = BackendCatalog::find(engineId, variantId, &found);
    if (!found) {
        fail(tr("找不到引擎 %1 的變體 %2。").arg(engineId, variantId));
        return;
    }

    emitLog(tr("開始安裝：%1").arg(spec.name));
    emitLog(tr("安裝位置：%1").arg(QDir::toNativeSeparators(stage)));

    appendPythonTasks(engineId, variantId);
    runNext();
}

void BackendInstaller::Session::appendPythonTasks(const QString &engineId, const QString &variantId)
{
    const QString pyRoot = BackendCatalog::pythonRoot();
    const QString pyExe = BackendCatalog::pythonExecutable();

    if (pyExe.isEmpty()) {
        if (QString::fromLatin1(kEmbeddablePythonSha256).isEmpty()) {
            fail(tr("安全設定遺失：嵌入式 Python 套件缺少 SHA-256 雜湊值，無法驗證下載完整性。請更新 kEmbeddablePythonSha256 後重試。"));
            return;
        }
        Task download;
        download.type = TaskType::Download;
        download.label = tr("下載 Python 執行環境");
        download.weight = 6;
        download.url = QString::fromLatin1(kEmbeddablePythonUrl);
        download.sources = {{QUrl(QString::fromLatin1(kEmbeddablePythonUrl)),
                            QStringLiteral("sha256:") + QString::fromLatin1(kEmbeddablePythonSha256),
                            -1}};
        download.filePath = QDir(pyRoot).filePath(".download/python.zip");
        download.targetDir = pyRoot;
        m_queue << download;

        Task extract;
        extract.type = TaskType::Extract;
        extract.label = tr("解壓 Python 執行環境");
        extract.weight = 2;
        extract.filePath = download.filePath;
        extract.targetDir = pyRoot;
        extract.isTar = false;
        m_queue << extract;

        Task patch;
        patch.type = TaskType::PatchPython;
        patch.label = tr("啟用 Python 套件搜尋路徑");
        patch.weight = 1;
        m_queue << patch;
    } else {
        emitLog(tr("Python 執行環境已存在，略過下載。"));
        Task patch;
        patch.type = TaskType::PatchPython;
        patch.label = tr("檢查 Python 套件搜尋路徑");
        patch.weight = 1;
        m_queue << patch;
    }

    // Pip provisioning is gated on pip actually being importable, NOT on whether
    // python.exe exists. A previous run can leave a working interpreter without
    // pip (bootstrap interrupted, or a get-pip download that failed hash
    // verification), and gating on python alone made that state permanent:
    // every retry skipped the download and died later with "No module named pip".
    // Probing pip here lets a retry heal the environment on its own.
    //
    // The probe is queued as a task rather than run inline: spawning the
    // interpreter and importing pip measured ~45 ms (bounded by an 8 s wait) and
    // doing it while the queue is built blocked the UI thread for no reason.
    // Running it as a step also means it sees the interpreter this run just
    // extracted, instead of the pre-install state.
    Task probePip;
    probePip.type = TaskType::ProbePip;
    probePip.label = tr("檢查 pip 是否可用");
    probePip.weight = 0;   // a check, not provisioning work
    m_queue << probePip;

    bool found = false;
    const BackendSpec spec = BackendCatalog::find(engineId, variantId, &found);
    if (!found || spec.pipPackages.isEmpty()) {
        fail(tr("找不到 transcribe.cpp runtime 規格。"));
        return;
    }

    // SECURITY: download every direct wheel first so pip only runs bytes whose
    // SHA-256 matches the catalog. Installing the API and native wheels in one
    // --no-deps call prevents pip from fetching an unpinned dependency.
    for (const QString &package : spec.pipPackages) {
        Task wheel;
        wheel.type = TaskType::Download;
        wheel.label = tr("下載 transcribe.cpp runtime");
        wheel.weight = 4;
        wheel.url = package;
        const QString fileName = QUrl(package).fileName();
        wheel.filePath = QDir(pyRoot).filePath(".download/" + fileName);
        wheel.sources = {{QUrl(package),
                          QStringLiteral("sha256:") + spec.pipPackageHashes.value(package),
                          -1}};
        wheel.targetDir = pyRoot;
        m_queue << wheel;
    }

    Task pip;
    pip.type = TaskType::PipInstall;
    pip.label = tr("安裝 transcribe.cpp runtime");
    pip.weight = 8;
    pip.arguments = spec.pipPackages;
    m_queue << pip;

    Task copyRunner;
    copyRunner.type = TaskType::CopyRunner;
    copyRunner.label = tr("佈署本地轉寫腳本");
    copyRunner.weight = 1;
    m_queue << copyRunner;

    // A manifest is written only after the runtime imports and registers at
    // least one compute backend. This catches a broken shared site-packages
    // tree that a bare pip exit code would miss.
    Task probeRuntime;
    probeRuntime.type = TaskType::RunProcess;
    probeRuntime.label = tr("驗證 transcribe.cpp runtime");
    probeRuntime.weight = 1;
    probeRuntime.command = QDir(pyRoot).filePath("python.exe");
    probeRuntime.workingDir = pyRoot;
    probeRuntime.arguments = {
        QStringLiteral("-c"),
        QStringLiteral("import transcribe_cpp as t; assert t.backends(); "
                       "print(t.native_version(), t.native_provider())")
    };
    m_queue << probeRuntime;

    Task finalize;
    finalize.type = TaskType::Finalize;
    finalize.label = tr("完成");
    finalize.weight = 1;
    finalize.targetDir = pyRoot;
    m_queue << finalize;
}

// Queues the get-pip download and its bootstrap run in front of whatever is
// still pending. Called by the ProbePip step when pip is not importable, so the
// weights have to be folded back into the totals afterwards.
void BackendInstaller::Session::prependPipBootstrapTasks()
{
    const QString pyRoot = BackendCatalog::pythonRoot();

    Task getpip;
    getpip.type = TaskType::Download;
    getpip.label = tr("下載 pip 引導器");
    getpip.weight = 1;
    getpip.url = QString::fromLatin1(kGetPipUrl);
    // Same ordered source list the inline path used: the commit-addressed
    // bootstrap URL first, the rolling mirror as the verified fallback.
    const QString getPipDigest = QStringLiteral("sha256:")
        + QString::fromLatin1(kGetPipSha256);
    getpip.sources = {{QUrl(QString::fromLatin1(kGetPipUrl)), getPipDigest, -1},
                      {QUrl(QString::fromLatin1(kGetPipMirrorUrl)), getPipDigest, -1}};
    getpip.filePath = QDir(pyRoot).filePath(".download/get-pip.py");
    getpip.targetDir = pyRoot;

    Task bootstrap;
    bootstrap.type = TaskType::RunProcess;
    bootstrap.label = tr("安裝 pip");
    bootstrap.weight = 3;
    bootstrap.command = pyRoot + "/python.exe";
    bootstrap.workingDir = pyRoot;
    bootstrap.arguments << QDir(pyRoot).filePath(".download/get-pip.py")
                        << "--no-warn-script-location";

    m_queue.prepend(bootstrap);
    m_queue.prepend(getpip);
    recomputeTotalWeight();
}

void BackendInstaller::Session::runNext()
{
    if ((m_downloadJob && m_downloadJob->isRunning()) || m_process) {
        return;
    }

    if (m_queue.isEmpty()) {
        fail(tr("安裝流程結束但沒有產生有效結果。"));
        return;
    }

    if (m_totalWeight == 0) {
        for (const Task &task : m_queue) m_totalWeight += task.weight;
    }
    Task task = m_queue.takeFirst();

    switch (task.type) {
    case TaskType::Download: {
        m_currentDownloadLabel = task.label;
        m_currentDownloadTotal = 0;
        m_currentDownloadReceived = 0;
        m_downloadCounted = false;
        m_currentTaskWeight = task.weight;
        m_downloadJob = new DownloadJob(this);
        connect(m_downloadJob, &DownloadJob::logLine, this,
                [this](const QString &line) { emitLog(line); });
        connect(m_downloadJob, &DownloadJob::progress, this,
                [this](qint64 received, qint64 total) {
            m_currentDownloadReceived = received;
            if (total > 0) m_currentDownloadTotal = total;
            updateProgress();
        });
        connect(m_downloadJob, &DownloadJob::finished, this,
                [this, task](bool ok, const QString &message) {
            DownloadJob *job = m_downloadJob;
            m_downloadJob = nullptr;
            if (job) job->deleteLater();
            if (!m_busy) return;
            if (!m_downloadCounted) {
                m_doneWeight += m_currentTaskWeight;
                m_downloadCounted = true;
            }
            if (!ok) { fail(message); return; }
            emitLog(tr("下載完成：%1").arg(task.filePath));
            if (task.url.endsWith(QLatin1String(".whl"), Qt::CaseInsensitive))
                m_wheelPathMap[task.url] = task.filePath;
            runNext();
        });
        DownloadJob::Request request;
        request.destinationPath = task.filePath;
        request.sources = task.sources;
        m_downloadJob->start(request);
        emitProgress(0, task.label);
        break;
    }
    case TaskType::Extract: {
        emitLog(tr("解壓：%1").arg(task.filePath));
        // D-05: 避免 powershell 單引號轉義被 ";`$ 等突破，使用 tar 優先處理 zip
        // 並對資產名做安全過濾
        const QString assetName = QFileInfo(task.filePath).fileName();
        const QString unsafeChars = QStringLiteral(";`$|&()\"%?*<>");
        bool hasUnsafeChar = false;
        for (const QChar c : unsafeChars)
            if (assetName.contains(c)) { hasUnsafeChar = true; break; }
        if (hasUnsafeChar) {
            fail(tr("資產名包含不安全字元，已拒絕解壓：%1").arg(assetName));
            return;
        }
        // R-03: reject path traversal inside the archive before touching disk.
        // Runs tar -tf asynchronously: a 600 MB+ archive can take tens of
        // seconds to list, and the former synchronous validation waited for
        // up to 60 s directly on the UI thread.
        if (QStandardPaths::findExecutable("tar").isEmpty()) {
            fail(tr("找不到 tar 執行檔，無法驗證封包內容。請安裝 Windows tar / bsdtar 後重試。"));
            return;
        }
        QProcess *lister = new QProcess(this);
        m_process = lister;
        lister->setProcessChannelMode(QProcess::SeparateChannels);
        lister->start("tar", {"-tf", task.filePath});
        connect(lister, &QProcess::errorOccurred, this, [this, lister](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart && m_process == lister)
                fail(tr("找不到 tar 執行檔，無法驗證封包內容。請安裝 Windows tar / bsdtar 後重試。"));
        });
        connect(lister, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, task, lister](int exitCode) {
            if (m_process == lister) m_process = nullptr;
            const QString listing = QString::fromLocal8Bit(lister->readAllStandardOutput());
            lister->deleteLater();
            if (!m_busy) return;
            if (exitCode == 0) {
                for (const QString &member : listing.split('\n', Qt::SkipEmptyParts)) {
                    if (!isSafeArchiveName(member)) {
                        fail(tr("封包包含不安全路徑，已拒絕解壓：%1").arg(member.trimmed()));
                        return;
                    }
                }
            }
            // exitCode != 0: unreadable listing; let extraction report it.
            startExtraction(task);
        });
        emitProgress(0, task.label);
        break;
    }
    case TaskType::RunProcess: {
        m_recentOutput.clear();
        if (!isAllowedInstallerCommand(task.command)) {
            fail(tr("安裝程式拒絕執行未允許的執行檔：%1").arg(task.command));
            return;
        }
        QProcess *proc = new QProcess(this);
        m_process = proc;
        if (!task.workingDir.isEmpty()) proc->setWorkingDirectory(task.workingDir);
        proc->setProcessChannelMode(QProcess::MergedChannels);
        connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                if (m_process != proc) return;
                fail(tr("無法啟動程序：%1").arg(proc->errorString()));
            }
        });
        // Handlers are wired BEFORE start(): without a synchronous wait the old
        // order could miss a child that starts and finishes immediately, and a
        // start failure now arrives through errorOccurred above instead of a
        // waitForStarted(8000) that stalled the UI thread.
        connectProcessOutput(proc, 4000);
        connect(proc, &QProcess::started, this, [this, proc] {
            if (m_process != proc) return;
            emitLog(tr("程序已啟動，工作目錄：%1")
                            .arg(QDir::toNativeSeparators(proc->workingDirectory())));
        });
        connect(proc, &QProcess::finished, this, [this, task, proc](int code) {
            if (m_process == proc) m_process = nullptr;
            proc->deleteLater();
            if (!m_busy) return;
            const QString err = m_recentOutput.trimmed().right(600);
            m_recentOutput.clear();
            if (code != 0 && task.expectZeroExit) {
                fail(tr("%1 失敗（代碼 %2）：%3").arg(task.label).arg(code).arg(err));
                return;
            }
            runNext();
        });
        proc->start(task.command, task.arguments);
        emitProgress(0, task.label);
        break;
    }
    case TaskType::ProbePip: {
        const QString python = BackendCatalog::pythonExecutable();
        if (python.isEmpty()) {
            // Nothing to probe: fall through to the bootstrap so the missing
            // interpreter is reported by the run step, as before.
            emitLog(tr("偵測到 pip 尚未安裝，將自動修復。"));
            prependPipBootstrapTasks();
            runNext();
            break;
        }
        QProcess *proc = new QProcess(this);
        m_process = proc;
        proc->setProcessChannelMode(QProcess::MergedChannels);
        connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart || m_process != proc) return;
            m_process = nullptr;
            proc->deleteLater();
            emitLog(tr("偵測到 pip 尚未安裝，將自動修復。"));
            prependPipBootstrapTasks();
            if (m_busy) runNext();
        });
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [this, proc](int code, QProcess::ExitStatus) {
            if (m_process != proc) return;
            m_process = nullptr;
            proc->deleteLater();
            if (!m_busy) return;
            if (code == 0) {
                emitLog(tr("pip 已就緒，略過安裝。"));
            } else {
                emitLog(tr("偵測到 pip 尚未安裝，將自動修復。"));
                prependPipBootstrapTasks();
            }
            runNext();
        });
        // `import pip` is the only trustworthy readiness check: an interpreter
        // directory can exist without pip after an interrupted bootstrap.
        proc->start(python, {QStringLiteral("-c"), QStringLiteral("import pip")});
        emitProgress(0, task.label);
        break;
    }
    case TaskType::PatchPython: {
        const QString root = BackendCatalog::pythonRoot();
        const QStringList pthFiles = QDir(root).entryList({"python*._pth"});
        bool patched = false;
        for (const QString &name : pthFiles) {
            QFile file(QDir(root).filePath(name));
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
            QString content = QString::fromUtf8(file.readAll());
            file.close();
            bool changed = false;
            QStringList lines = content.split('\n');
            for (QString &line : lines) {
                const QString trimmed = line.trimmed().toLower();
                // D-07: 兼容 "import site # uncomment" 等註釋變體
                if (trimmed.startsWith("#import site") || trimmed.startsWith("# import site")) {
                    line = "import site"; changed = true;
                } else if (trimmed.startsWith("import site")) {
                    // 已啟用，確保大小寫正確
                    if (line.trimmed() != "import site") { line = "import site"; changed = true; }
                }
            }
            bool hasSitePackages = false;
            for (const QString &line : lines) {
                if (line.trimmed().compare("Lib/site-packages", Qt::CaseInsensitive) == 0) { hasSitePackages = true; break; }
            }
            if (!hasSitePackages) { lines.append("Lib/site-packages"); changed = true; }
            if (!content.contains("import site", Qt::CaseInsensitive)) {
                lines.append("import site"); changed = true;
            }
            if (changed) content = lines.join('\n');
            if (changed) {
                if (file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
                    file.write(content.toUtf8()); file.close(); patched = true;
                }
            }
        }
        emitLog(patched ? tr("已啟用 Python 套件搜尋路徑。") : tr("Python 套件路徑已就緒。"));
        runNext();
        break;
    }
    case TaskType::PipInstall: {
        const QString root = BackendCatalog::pythonRoot();
        const QString python = BackendCatalog::pythonExecutable();
        if (!QFileInfo::exists(python)) {
            fail(tr("找不到 Python，Python 執行環境初始化失敗。")); return;
        }
        emitLog(tr("安裝：%1").arg(task.arguments.join(' ')));
        QProcess *proc = new QProcess(this);
        m_process = proc;
        m_recentOutput.clear();
        if (!task.workingDir.isEmpty()) proc->setWorkingDirectory(task.workingDir);
        proc->setProcessChannelMode(QProcess::MergedChannels);
        QStringList args{"-m", "pip", "install", "--no-warn-script-location"};
        bool allDirectWheels = !task.arguments.isEmpty();
        QStringList resolvedArguments;
        for (const QString &package : task.arguments) {
            // Replace direct wheel URLs with the verified local copy downloaded earlier.
            resolvedArguments << m_wheelPathMap.value(package, package);
            if (!package.startsWith(QLatin1String("https://"))
                || !package.endsWith(QLatin1String(".whl"), Qt::CaseInsensitive)) {
                allDirectWheels = false;
            }
        }
        // Every Yumu runtime dependency is a hash-pinned direct wheel. Never let
        // pip resolve or download an unverified transitive package.
        if (allDirectWheels) args << "--force-reinstall" << "--no-deps";
        args += resolvedArguments;
        // Same order as RunProcess: wire output/completion before start() and let
        // errorOccurred report a failed start, instead of blocking the UI thread
        // in waitForStarted(8000).
        connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart || m_process != proc) return;
            fail(tr("無法啟動 pip：%1").arg(proc->errorString()));
            proc->deleteLater();
        });
        connectProcessOutput(proc, 4000);
        connect(proc, &QProcess::finished, this, [this, task, proc](int code) {
            if (m_process == proc) m_process = nullptr;
            proc->deleteLater();
            if (!m_busy) return;
            const QString err = m_recentOutput.trimmed().right(600);
            m_recentOutput.clear();
            if (code != 0) {
                fail(tr("%1 失敗（代碼 %2）：%3").arg(task.label).arg(code).arg(err));
                return;
            }
            runNext();
        });
        proc->start(python, args);
        emitProgress(0, task.label);
        break;
    }
    case TaskType::CopyRunner: {
        const QString root = BackendCatalog::pythonRoot();
        const QStringList candidates = {
            QDir(QCoreApplication::applicationDirPath()).filePath("scripts/local_asr_runner.py"),
            QDir(QCoreApplication::applicationDirPath()).filePath("local_asr_runner.py"),
            QDir(QCoreApplication::applicationDirPath()).filePath("../scripts/local_asr_runner.py")
        };
        bool copied = false;
        for (const QString &src : candidates) {
            if (QFileInfo::exists(src)) {
                QFile::remove(QDir(root).filePath("local_asr_runner.py"));
                if (QFile::copy(src, QDir(root).filePath("local_asr_runner.py"))) {
                    emitLog(tr("已佈署本地轉寫腳本。"));
                    copied = true;
                }
                break;
            }
        }
        if (!copied) {
            fail(tr("找不到 local_asr_runner.py（轉寫腳本），無法完成 Python 引擎安裝。"
                    "請確認程式目錄下的 scripts 資料夾完整。"));
            break;
        }
        runNext();
        break;
    }
    case TaskType::Finalize: {
        bool found = false;
        const BackendSpec spec = BackendCatalog::find(m_engineId, m_variantId, &found);
        if (!found || !BackendCatalog::isPythonRuntimeReady()) {
            fail(tr("Python 執行環境未完成初始化。")); return;
        }
        m_manifest = QJsonObject{
            {"engine", m_engineId},
            {"variant", m_variantId},
            {"complete", true},
            {"version", spec.version},
            {"package", "transcribe-cpp"},
            {"installedAt", QDateTime::currentDateTime().toString(Qt::ISODate)}
        };
        if (BackendCatalog::writeManifest(m_engineId, m_variantId, m_manifest)) {
            complete(m_manifest);
        } else {
            fail(tr("寫入安裝清單失敗。"));
        }
        break;
    }
    }
}

void BackendInstaller::Session::startExtraction(const Task &task)
{
    m_recentOutput.clear();
    QProcess *tar = new QProcess(this);
    m_process = tar;
    tar->setProcessChannelMode(QProcess::MergedChannels);
    const QString dest = task.isTar
        ? QDir(task.targetDir).filePath(".staging/extract")
        : task.targetDir;
    QDir().mkpath(dest);
    QStringList args;
    QString program;
    if (task.isTar) {
        args << "-xf" << task.filePath << "-C" << dest << "--strip-components=1";
        program = "tar";
    } else {
        // 優先嘗試 bsdtar 對 zip 的處理，失敗再回退到 PowerShell
        // 使用 tar 可避免 Expand-Archive 的注入風險
        if (QStandardPaths::findExecutable("tar").isEmpty()) {
            // 寫入臨時 PowerShell 腳本，以 -File 參數傳遞路徑，避免命令列轉義問題。
            const QString scriptDir = QDir(task.targetDir).filePath(".staging");
            QDir().mkpath(scriptDir);
            const QString scriptPath = QDir(scriptDir).filePath("extract.ps1");
            QFile scriptFile(scriptPath);
            if (scriptFile.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
                scriptFile.write(QByteArrayLiteral(
                    "param([Parameter(Mandatory=$true)][string]$LiteralPath, "
                    "[Parameter(Mandatory=$true)][string]$DestinationPath)\n"
                    "Expand-Archive -Force -LiteralPath $LiteralPath -DestinationPath $DestinationPath\n"));
                scriptFile.close();
            }
            args << "-NoProfile" << "-ExecutionPolicy" << "Bypass"
                 << "-File" << scriptPath
                 << "-LiteralPath" << task.filePath
                 << "-DestinationPath" << dest;
            program = "powershell";
        } else {
            args << "-xf" << task.filePath << "-C" << dest;
            program = "tar";
        }
    }
    tar->start(program, args);
    connectProcessOutput(tar, 2000, false);
    connect(tar, &QProcess::finished, this, [this, task, dest, tar](int code) {
        if (m_process == tar) m_process = nullptr;
        tar->deleteLater();
        if (!m_busy) return;
        const QString out = m_recentOutput.trimmed().right(400);
        m_recentOutput.clear();
        if (code != 0) { fail(tr("解壓失敗（代碼 %1）：%2").arg(code).arg(out)); return; }
        if (task.isTar) {
            QDirIterator it(dest, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString src = it.next();
                const QString rel = QDir(dest).relativeFilePath(src);
                const QString target = QDir(task.targetDir).filePath(rel);
                if (it.fileInfo().isDir()) QDir().mkpath(target);
                else { QDir().mkpath(QFileInfo(target).absolutePath()); QFile::remove(target); QFile::copy(src, target); }
            }
            QDir(dest).removeRecursively();
        }
        runNext();
    });
    emitProgress(0, task.label);
}

void BackendInstaller::Session::fail(const QString &message)
{
    emitLog(tr("✗ %1").arg(message));
    m_busy = false;
    if (m_downloadJob) { m_downloadJob->cancel(); m_downloadJob->deleteLater(); m_downloadJob = nullptr; }
    m_process = nullptr;
    const QString key = m_host ? m_host->sessionKey(m_engineId, m_variantId) : QString();
    if (m_host) m_host->onSessionFinished(key, false, message);
}

void BackendInstaller::Session::complete(const QJsonObject &manifest)
{
    Q_UNUSED(manifest);
    emitLog(tr("✓ 安裝完成：%1").arg(BackendInstaller::installLabel(m_engineId, m_variantId)));
    m_busy = false;
    const QString key = m_host ? m_host->sessionKey(m_engineId, m_variantId) : QString();
    if (m_host) m_host->onSessionFinished(key, true, tr("安裝完成。"));
}

void BackendInstaller::Session::recomputeTotalWeight()
{
    m_totalWeight = 0;
    for (const Task &task : m_queue) m_totalWeight += task.weight;
    m_totalWeight += m_doneWeight;
}

void BackendInstaller::Session::updateProgress()
{
    int percent;
    const qint64 base = static_cast<qint64>(m_doneWeight) * 100;
    if (m_totalWeight > 0 && m_currentTaskWeight > 0 && m_currentDownloadTotal > 0) {
        const qint64 taskPart = static_cast<qint64>(m_currentTaskWeight) * 100
                                * m_currentDownloadReceived / m_currentDownloadTotal;
        percent = static_cast<int>(qBound(0LL, base + taskPart, static_cast<qint64>(m_totalWeight) * 100 - 1)
                                   / m_totalWeight);
    } else if (m_totalWeight > 0) {
        percent = static_cast<int>(qBound(0LL, base, static_cast<qint64>(m_totalWeight) * 100 - 1)
                                   / m_totalWeight);
    } else {
        percent = 5;
    }
    emitProgress(qBound(0, percent, 99), m_currentDownloadLabel);
    if (!m_downloadCounted && m_currentDownloadTotal > 0
        && m_currentDownloadReceived >= m_currentDownloadTotal) {
        m_downloadCounted = true;
        m_doneWeight += m_currentTaskWeight;
    }
}

void BackendInstaller::Session::connectProcessOutput(QProcess *proc, int bufferSize, bool trimLog)
{
    const auto accumulate = [this, proc, bufferSize, trimLog](QString chunk) {
        m_recentOutput = (m_recentOutput + chunk).right(bufferSize);
        emitLog(trimLog ? chunk.trimmed() : chunk);
    };
    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc, accumulate] {
        accumulate(QString::fromLocal8Bit(proc->readAllStandardOutput()));
    });
    connect(proc, &QProcess::readyReadStandardError, this, [this, proc, accumulate] {
        accumulate(QString::fromLocal8Bit(proc->readAllStandardError()));
    });
}

// ---------------------------------------------------------------------------
// BackendInstaller – manager that multiplexes isolated sessions
// ---------------------------------------------------------------------------
BackendInstaller::BackendInstaller(QObject *parent) : QObject(parent)
{
}

BackendInstaller::~BackendInstaller()
{
    cancel();
    qDeleteAll(m_sessions);
}

QString BackendInstaller::installLabel(const QString &engineId, const QString &variantId)
{
    return BackendCatalog::find(engineId, variantId).name;
}

QString BackendInstaller::sessionKey(const QString &engineId, const QString &variantId) const
{
    return engineId.toLower() + "/" + variantId.toLower();
}

bool BackendInstaller::isBusy() const
{
    return !m_sessions.isEmpty();
}

bool BackendInstaller::isBusy(const QString &engineId, const QString &variantId) const
{
    return m_sessions.contains(sessionKey(engineId, variantId));
}

bool BackendInstaller::isPythonBusy() const
{
    for (auto *s : m_sessions) if (s && s->needsPython()) return true;
    return false;
}

void BackendInstaller::enqueuePythonPending(const QString &engineId, const QString &variantId)
{
    for (const auto &p : m_pendingPythonQueue) if (p.engineId == engineId && p.variantId == variantId) return;
    m_pendingPythonQueue.append({engineId, variantId});
}

void BackendInstaller::tryStartPendingPython()
{
    while (!m_pendingPythonQueue.isEmpty() && !isPythonBusy()) {
        const PendingInstall next = m_pendingPythonQueue.takeFirst();
        startSession(next.engineId, next.variantId);
    }
}

void BackendInstaller::startSession(const QString &engineId, const QString &variantId)
{
    const QString key = sessionKey(engineId, variantId);
    if (m_sessions.contains(key)) return;
    auto *session = new Session(this, engineId, variantId);
    m_sessions.insert(key, session);
    // ensure session deletes itself on finish via host cleanup
    session->start();
}

void BackendInstaller::install(const QString &engineId, const QString &variantId)
{
    const QString key = sessionKey(engineId, variantId);
    if (m_sessions.contains(key)) return; // already installing this variant

    bool found = false;
    BackendCatalog::find(engineId, variantId, &found);
    if (!found) {
        emit finished(engineId, variantId, false, tr("找不到引擎 %1 的變體 %2。").arg(engineId, variantId));
        return;
    }

    // Every install writes the same shared Python/site-packages tree, so only
    // one session may run at a time; later requests wait instead of racing pip.
    if (isPythonBusy()) {
        enqueuePythonPending(engineId, variantId);
        const QString msg = tr("Python 執行環境正由 [%1/%2] 佔用，[%3/%4] 已排入等候佇列（隊列 %5）。")
            .arg(m_sessions.keys().join(","), QString::number(m_sessions.size()),
                 engineId, variantId, QString::number(m_pendingPythonQueue.size()));
        emit logLineDetailed(engineId, variantId, msg);
        return;
    }

    startSession(engineId, variantId);
}

void BackendInstaller::onSessionFinished(const QString &key, bool ok, const QString &message)
{
    auto *session = m_sessions.take(key);
    QString engine, variant;
    if (session) {
        engine = session->engineId();
        variant = session->variantId();
        session->deleteLater();
    } else {
        const int slash = key.indexOf('/');
        if (slash >= 0) { engine = key.left(slash); variant = key.mid(slash+1); }
        else { engine = key; variant = ""; }
    }
    emit finished(engine, variant, ok, message);
    // 若是 Python 任務完成，嘗試喚醒隊列中的下一個
    tryStartPendingPython();
}

void BackendInstaller::cancel()
{
    // 取消所有進行中的安裝與排隊
    // Iterate a snapshot: cancelSession() -> fail() -> onSessionFinished() removes the
    // session from m_sessions, which would invalidate the iterator mid-loop (UB).
    const QList<Session *> sessions = m_sessions.values();
    for (auto *s : sessions) if (s) s->cancelSession();
    // pending python queue: notify cancelled
    for (const auto &p : m_pendingPythonQueue) {
        emit finished(p.engineId, p.variantId, false, tr("使用者已取消安裝。"));
        emit logLineDetailed(p.engineId, p.variantId, tr("✗ 使用者已取消安裝（排隊中）。"));
    }
    m_pendingPythonQueue.clear();
}

void BackendInstaller::cancel(const QString &engineId, const QString &variantId)
{
    const QString key = sessionKey(engineId, variantId);
    if (m_sessions.contains(key)) {
        m_sessions.value(key)->cancelSession();
        return;
    }
    // 若在排隊中則移除
    for (int i = 0; i < m_pendingPythonQueue.size(); ++i) {
        if (m_pendingPythonQueue[i].engineId.compare(engineId, Qt::CaseInsensitive)==0
            && m_pendingPythonQueue[i].variantId.compare(variantId, Qt::CaseInsensitive)==0) {
            m_pendingPythonQueue.removeAt(i);
            emit finished(engineId, variantId, false, tr("使用者已取消安裝。"));
            emit logLineDetailed(engineId, variantId, tr("✗ 使用者已取消安裝（排隊中）。"));
            return;
        }
    }
}
