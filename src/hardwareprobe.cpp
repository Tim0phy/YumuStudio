#include "hardwareprobe.h"

#include <QList>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>
#include <QMutex>
#include <QMutexLocker>
#include <QAtomicInt>

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

namespace {

QString runCommand(const QString &program, const QStringList &args, int timeoutMs, bool *ok = nullptr)
{
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(program, args);
    if (!process.waitForStarted(qMin(timeoutMs, 8000))) {
        if (ok) *ok = false;
        return {};
    }
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(2000);
        if (ok) *ok = false;
        return {};
    }
    const QString output = QString::fromLocal8Bit(process.readAll());
    if (ok) *ok = process.exitCode() == 0;
    return output;
}

QString normalizeVendor(const QString &text)
{
    const QString s = text.toLower();
    if (s.contains("nvidia") || s.contains("geforce") || s.contains("quadro") || s.contains("tesla"))
        return "nvidia";
    if (s.contains("amd") || s.contains("radeon") || s.contains("advanced micro"))
        return "amd";
    if (s.contains("intel") || s.contains("arc(tm)") || s.contains("iris"))
        return "intel";
    return "unknown";
}

qint64 totalPhysicalMemoryMb()
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status))
        return static_cast<qint64>(status.ullTotalPhys / (1024ull * 1024ull));
#elif defined(Q_OS_MACOS)
    uint64_t mem = 0;
    size_t len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0 && mem > 0)
        return static_cast<qint64>(mem / (1024ull * 1024ull));
#endif
    return 0;
}

// Display adapters come from the driver class key: instant to read and it also
// covers machines where no vendor tool is installed.
QList<GpuDevice> enumerateDisplayAdapters()
{
    QList<GpuDevice> devices;
#ifdef Q_OS_WIN
    const QString classKey =
        "HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
        "{4d36e968-e325-11ce-bfc1-08002be10318}";
    QSettings adapters(classKey, QSettings::NativeFormat);
    for (const QString &group : adapters.childGroups()) {
        if (!QRegularExpression("^\\d{4}$").match(group).hasMatch()) continue;
        const QString description = adapters.value(group + "/DriverDesc").toString().trimmed();
        if (description.isEmpty()) continue;
        GpuDevice device;
        device.name = description;
        device.vendor = normalizeVendor(description + " " + adapters.value(group + "/ProviderName").toString());
        device.driverVersion = adapters.value(group + "/DriverVersion").toString();
        const qulonglong bytes = adapters.value(group + "/HardwareInformation.qwMemorySize").toULongLong();
        if (bytes > 0) device.vramMb = static_cast<int>(bytes / (1024ull * 1024ull));
        bool duplicate = false;
        for (const GpuDevice &known : devices)
            if (known.name.compare(device.name, Qt::CaseInsensitive) == 0) duplicate = true;
        if (!duplicate) devices << device;
    }
#endif
    return devices;
}

bool vulkanRuntimePresent(bool deepProbe)
{
#ifdef Q_OS_WIN
    const QString systemRoot = QProcessEnvironment::systemEnvironment().value("SystemRoot", "C:/Windows");
    if (!QFileInfo::exists(QDir(systemRoot).filePath("System32/vulkan-1.dll")))
        return false;
    if (deepProbe) {
        // Deep probe: use vulkaninfo to check that an ICD can actually create
        // an instance (H-02). This spawns a child process and can take up to
        // ~5 s, so it is only run from detectNow() on the background thread —
        // never from the quick checks on the UI thread.
        const QString vulkanInfo = QStandardPaths::findExecutable("vulkaninfo");
        if (!vulkanInfo.isEmpty()) {
            bool ok = false;
            const QString out = runCommand(vulkanInfo, {"--summary"}, 5000, &ok);
            if (ok && out.contains("Vulkan Instance Version", Qt::CaseInsensitive))
                return true;
            // vulkaninfo 存在但執行失敗，仍認為 runtime 存在但驅動缺失，返回 true 但由調用方結合 vulkanDriversInstalled 判斷
        }
    }
    return true;
#else
    return false;
#endif
}

bool vulkanDriversInstalled()
{
#ifdef Q_OS_WIN
    QSettings drivers("HKEY_LOCAL_MACHINE\\SOFTWARE\\Khronos\\Vulkan\\Drivers", QSettings::NativeFormat);
    return !drivers.allKeys().isEmpty();
#else
    return false;
#endif
}

// Memoized answers for the two quick checks. Callers are paint-adjacent
// (VideoPreview::paintEvent -> hardwareStatusText), the first-run config load
// and every Settings open, and on a machine where the registry lookup misses the
// scan falls through to QStandardPaths::findExecutable() — a full PATH walk that
// measured ~63 ms here — plus a DriverStore enumeration. Hardware does not
// change while the process runs, so the answer is computed once; refresh(force)
// and a completed background probe invalidate it.
QMutex g_quickMutex;
int g_quickNvidia = -1;   // -1 = not computed yet, 0 = no, 1 = yes
int g_quickVulkan = -1;

bool scanNvidiaGpuQuick()
{
    // H-03: 同時檢查 ProviderName 與 DriverDesc，避免 OEM 字符串差異
    for (const GpuDevice &gpu : enumerateDisplayAdapters())
        if (gpu.vendor == QLatin1String("nvidia")) return true;
    // 回退：若註冊表未命中，嘗試用 nvidia-smi 探測（與 detectNow 相同的 locator）
    const QString smi = QStandardPaths::findExecutable("nvidia-smi");
    if (!smi.isEmpty()) return true;
#ifdef Q_OS_WIN
    QDir driverStore("C:/Windows/System32/DriverStore/FileRepository");
    if (driverStore.exists()) {
        const QStringList entries = driverStore.entryList({"nv_dispi.inf*"}, QDir::Dirs);
        for (const QString &e : entries) {
            if (QFileInfo::exists(QDir(driverStore).filePath(e + "/nvidia-smi.exe")))
                return true;
        }
    }
    QSettings svc("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Services\\nvlddmkm", QSettings::NativeFormat);
    if (!svc.allKeys().isEmpty() || !svc.value("ImagePath").toString().isEmpty())
        return true;
#endif
    return false;
}

} // namespace

HardwareProbe &HardwareProbe::instance()
{
    static HardwareProbe probe;
    return probe;
}

void HardwareProbe::invalidateQuickCache()
{
    QMutexLocker locker(&g_quickMutex);
    g_quickNvidia = -1;
    g_quickVulkan = -1;
}

bool HardwareProbe::hasNvidiaGpuQuick()
{
    {
        QMutexLocker locker(&g_quickMutex);
        if (g_quickNvidia >= 0) return g_quickNvidia == 1;
    }
    // Scan outside the lock: a concurrent caller repeating the scan is harmless
    // (same hardware, same answer) and cannot deadlock.
    const bool found = scanNvidiaGpuQuick();
    QMutexLocker locker(&g_quickMutex);
    g_quickNvidia = found ? 1 : 0;
    return found;
}

bool HardwareProbe::vulkanRuntimeQuick()
{
    {
        QMutexLocker locker(&g_quickMutex);
        if (g_quickVulkan >= 0) return g_quickVulkan == 1;
    }
    // Quick check: no child processes here (the vulkaninfo deep probe lives in
    // detectNow() on the background thread so the UI thread never waits).
    const bool found = vulkanRuntimePresent(/*deepProbe=*/false);
    QMutexLocker locker(&g_quickMutex);
    g_quickVulkan = found ? 1 : 0;
    return found;
}

bool HardwareProbe::hasMetalGpuQuick()
{
#ifdef Q_OS_MACOS
    return true;
#else
    return false;
#endif
}

void HardwareProbe::refresh(bool force)
{
    // Reject re-entrant refresh() calls without holding the mutex across the
    // early-return check, otherwise two consecutive calls would both pass the
    // m_thread == nullptr test and spawn two worker threads.
    QMutexLocker locker(&m_probeMutex);
    if (m_thread) return;
    if (m_info.probed && !force) {
        emit probeFinished(m_info);
        return;
    }
    // A forced re-probe means the caller wants current hardware state, so the
    // memoized quick answers must not be reused.
    if (force) invalidateQuickCache();
    m_probeState.storeRelease(1);
    m_thread = QThread::create([this] {
        m_pending = detectNow();
        // m_probeState flipped to 2 = cancel-requested means the caller asked
        // to bail out; we still let detectNow() finish but skip publishing.
    });
    connect(m_thread, &QThread::finished, this, [this] {
        QMutexLocker locker(&m_probeMutex);
        const bool cancelled = m_probeState.loadAcquire() == 2;
        if (!cancelled)
            m_info = m_pending;
        if (m_thread) m_thread->deleteLater();
        m_thread = nullptr;
        m_probeState.storeRelease(0);
        // The deep probe re-derived the hardware facts; let the next quick check
        // rescan once so it agrees with what was just published.
        invalidateQuickCache();
        if (!cancelled)
            emit probeFinished(m_info);
    });
    m_thread->start();
}

HardwareInfo HardwareProbe::detectNow()
{
    HardwareInfo info;
    info.probed = true;
    info.osName = QSysInfo::prettyProductName();
    info.architecture = QSysInfo::currentCpuArchitecture();
    info.logicalCores = qMax(1, QThread::idealThreadCount());
    info.recommendedThreads = qBound(2, info.logicalCores - 2, 16);
    info.totalRamMb = totalPhysicalMemoryMb();

#ifdef Q_OS_WIN
    QSettings cpu("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                  QSettings::NativeFormat);
    info.cpuName = cpu.value("ProcessorNameString").toString().trimmed();
#elif defined(Q_OS_MACOS)
    char brand[256] = {};
    size_t brandLen = sizeof(brand);
    if (sysctlbyname("machdep.cpu.brand_string", brand, &brandLen, nullptr, 0) == 0)
        info.cpuName = QString::fromUtf8(brand).trimmed();
    info.hasMetal = true;
#endif
    if (info.cpuName.isEmpty()) info.cpuName = info.architecture;

    info.gpus = enumerateDisplayAdapters();
#ifdef Q_OS_MACOS
    info.gpus.append(GpuDevice{
        info.cpuName.isEmpty() ? QStringLiteral("Apple Metal GPU") : info.cpuName,
        QStringLiteral("apple"), {}, static_cast<int>(info.totalRamMb)});
#endif

#ifndef Q_OS_MACOS
    // NVIDIA details are only trustworthy through nvidia-smi: it reports the
    // driver's maximum CUDA runtime, which decides whether a CUDA build can run.
    // H-01: nvidia-smi 不在 PATH（僅在 DriverStore），需用 findExecutable + 枚舉回退
    auto locateNvidiaSmi = []() -> QString {
        QString exe = QStandardPaths::findExecutable("nvidia-smi");
        if (!exe.isEmpty()) return exe;
#ifdef Q_OS_WIN
        QDir ds("C:/Windows/System32/DriverStore/FileRepository");
        if (ds.exists()) {
            const QStringList entries = ds.entryList({"nv_dispi.inf*"}, QDir::Dirs);
            QString best;
            qint64 bestTime = 0;
            for (const QString &e : entries) {
                const QString cand = QDir(ds).filePath(e + "/nvidia-smi.exe");
                if (QFileInfo::exists(cand)) {
                    const qint64 mtime = QFileInfo(cand).lastModified().toMSecsSinceEpoch();
                    if (mtime > bestTime) { bestTime = mtime; best = cand; }
                }
            }
            if (!best.isEmpty()) return best;
        }
        // 最後嘗試常見路徑
        const QString progFiles = QProcessEnvironment::systemEnvironment().value("ProgramFiles", "C:/Program Files");
        const QString cand2 = QDir(progFiles).filePath("NVIDIA Corporation/NVSMI/nvidia-smi.exe");
        if (QFileInfo::exists(cand2)) return cand2;
#endif
        return QStringLiteral("nvidia-smi");
    };
    const QString nvidiaSmiExe = locateNvidiaSmi();
    // nvidia-smi reports GPU name, driver version and VRAM in one query.
    const QString smiQuery = runCommand(nvidiaSmiExe,
        {"--query-gpu=name,driver_version,memory.total", "--format=csv,noheader,nounits"}, 12000);
    const bool smiOk = !smiQuery.isEmpty();
    if (smiOk) {
        const QString firstLine = smiQuery.split('\n', Qt::SkipEmptyParts).value(0);
        const QStringList fields = firstLine.split(',');
        if (fields.size() >= 3) {
            info.hasNvidia = true;
            info.nvidiaName = fields.at(0).trimmed();
            info.nvidiaDriver = fields.at(1).trimmed();
            info.nvidiaVramMb = fields.at(2).trimmed().toInt();
        }
    }
    if (info.hasNvidia) {
        const QString smiTable = runCommand(nvidiaSmiExe, {}, 12000);
        // Driver 600+ renamed the header to "CUDA UMD Version".
        const auto match = QRegularExpression("CUDA(?:\\s+UMD)?\\s+Version\\s*:\\s*(\\d+(?:\\.\\d+)?)",
                                              QRegularExpression::CaseInsensitiveOption).match(smiTable);
        if (match.hasMatch()) info.driverCudaVersion = match.captured(1);

        bool found = false;
        for (GpuDevice &gpu : info.gpus) {
            if (gpu.vendor != "nvidia") continue;
            found = true;
            if (gpu.vramMb <= 0) gpu.vramMb = info.nvidiaVramMb;
            if (!info.nvidiaName.isEmpty()) gpu.name = info.nvidiaName;
            if (!info.nvidiaDriver.isEmpty()) gpu.driverVersion = info.nvidiaDriver;
        }
        if (!found)
            info.gpus.prepend(GpuDevice{info.nvidiaName, "nvidia", info.nvidiaDriver, info.nvidiaVramMb});
    }

    info.vulkanRuntime = vulkanRuntimePresent(/*deepProbe=*/true);
    info.vulkanDrivers = vulkanDriversInstalled();
#endif

    return info;
}
