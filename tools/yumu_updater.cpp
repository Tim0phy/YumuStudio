#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::wstring toLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return s;
}

bool isPreservedTopLevelEntry(const std::wstring &name) {
    const std::wstring lower = toLower(name);
    return lower == L"config"
        || lower == L"engines"
        || lower == L"models"
        || lower == L"portable.flag"
        || lower == L"portable.ini";
}

bool copyFileWithRetry(const fs::path &src, const fs::path &dst) {
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (CopyFileW(src.c_str(), dst.c_str(), FALSE))
            return true;
        const DWORD err = GetLastError();
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED && err != ERROR_LOCK_VIOLATION)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    return false;
}

void launchExecutable(const fs::path &exePath, const fs::path &workDir) {
    if (exePath.empty()) return;
    std::wstring cmdLine = L"\"" + exePath.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exePath.c_str(),
                       cmdLine.data(),
                       nullptr,
                       nullptr,
                       FALSE,
                       0,
                       nullptr,
                       workDir.empty() ? nullptr : workDir.c_str(),
                       &si,
                       &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void bestEffortCleanup(const fs::path &cleanupDir) {
    if (cleanupDir.empty()) return;
    std::error_code ec;
    fs::remove_all(cleanupDir, ec);

    wchar_t selfPath[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        MoveFileExW(selfPath, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(cleanupDir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;

    DWORD pid = 0;
    fs::path sourceDir;
    fs::path targetDir;
    fs::path relaunchExe;
    fs::path cleanupDir;

    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        auto nextValue = [&](fs::path &out) {
            if (i + 1 < argc) {
                out = fs::path(argv[++i]);
            }
        };
        if (arg == L"--pid" && i + 1 < argc) {
            pid = static_cast<DWORD>(std::wcstoul(argv[++i], nullptr, 10));
        } else if (arg == L"--source") {
            nextValue(sourceDir);
        } else if (arg == L"--target") {
            nextValue(targetDir);
        } else if (arg == L"--relaunch") {
            nextValue(relaunchExe);
        } else if (arg == L"--cleanup") {
            nextValue(cleanupDir);
        }
    }
    LocalFree(argv);

    if (sourceDir.empty() || targetDir.empty())
        return 2;

    if (pid != 0) {
        HANDLE hProc = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (hProc) {
            WaitForSingleObject(hProc, 30000);
            CloseHandle(hProc);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }

    std::error_code ec;
    if (!fs::is_directory(sourceDir, ec)) {
        launchExecutable(relaunchExe, targetDir);
        return 3;
    }

    fs::create_directories(targetDir, ec);

    bool copyOk = true;
    for (fs::recursive_directory_iterator it(sourceDir, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec;
         it.increment(ec)) {
        const fs::path rel = it->path().lexically_relative(sourceDir);
        if (rel.empty()) continue;

        const std::wstring topName = rel.begin()->wstring();
        if (isPreservedTopLevelEntry(topName)) {
            if (it->is_directory(ec))
                it.disable_recursion_pending();
            continue;
        }

        const fs::path dst = targetDir / rel;
        if (it->is_directory(ec)) {
            fs::create_directories(dst, ec);
            if (ec) {
                copyOk = false;
                break;
            }
        } else if (it->is_regular_file(ec)) {
            fs::create_directories(dst.parent_path(), ec);
            if (!copyFileWithRetry(it->path(), dst)) {
                copyOk = false;
                break;
            }
        }
    }

    if (ec) copyOk = false;

    if (!copyOk) {
        MessageBoxW(nullptr,
                    L"Yumu Studio failed to copy all update files. Please close any running instances and try updating again.",
                    L"Yumu Studio Update",
                    MB_OK | MB_ICONERROR);
        return 4;
    }

    launchExecutable(relaunchExe, targetDir);
    bestEffortCleanup(cleanupDir);

    return 0;
}
