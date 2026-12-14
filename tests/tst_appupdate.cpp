#include <QtTest>

#include "appupdatechecker.h"
#include "appupdateinstaller.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>

namespace {
QByteArray readTextFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return f.readAll();
}

bool writeTextFile(const QString &path, const QByteArray &data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return f.write(data) == data.size();
}
} // namespace

class AppUpdateTest : public QObject {
    Q_OBJECT

private slots:
    void versionComparison();
    void parseReleaseJsonInstallerMode();
    void parseReleaseJsonPortableModeAndUntrustedHostRejected();
    void parseSha256FromChecksums();
    void portableUpdaterPreservesUserData();
    void installerRejectsUntrustedOrIncompleteReleases();
    void installerValidatesExtractedTreeAndPayloadDir();
};

void AppUpdateTest::versionComparison()
    {
        QVERIFY(AppUpdateChecker::isNewerVersion(QStringLiteral("2.0.0"), QStringLiteral("v2.0.1")));
        QVERIFY(AppUpdateChecker::isNewerVersion(QStringLiteral("2.0.2"), QStringLiteral("2.1.0")));
        QVERIFY(!AppUpdateChecker::isNewerVersion(QStringLiteral("2.0.2"), QStringLiteral("v2.0.2")));
        QVERIFY(!AppUpdateChecker::isNewerVersion(QStringLiteral("2.1.0"), QStringLiteral("2.0.9")));
        QVERIFY(!AppUpdateChecker::isNewerVersion(QStringLiteral("2.0.2"), QStringLiteral("")));
    }

void AppUpdateTest::parseReleaseJsonInstallerMode()
    {
        const QByteArray json = R"({
            "tag_name": "v2.0.3",
            "html_url": "https://github.com/Tim0phy/YumuStudio/releases/tag/v2.0.3",
            "body": "## Changes\n- In-app updater",
            "assets": [
                {
                    "name": "YumuStudio-2.0.3-Portable.zip",
                    "size": 104857600,
                    "browser_download_url": "https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/YumuStudio-2.0.3-Portable.zip",
                    "digest": "sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
                },
                {
                    "name": "YumuStudio-2.0.3-Setup.exe",
                    "size": 94371840,
                    "browser_download_url": "https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/YumuStudio-2.0.3-Setup.exe",
                    "digest": "sha256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
                },
                {
                    "name": "YumuStudio-2.0.3-macos-x86_64.dmg",
                    "size": 89000000,
                    "browser_download_url": "https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/YumuStudio-2.0.3-macos-x86_64.dmg",
                    "digest": "sha256:dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd"
                },
                {
                    "name": "YumuStudio-2.0.3-macos.dmg",
                    "size": 87000000,
                    "browser_download_url": "https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/YumuStudio-2.0.3-macos.dmg",
                    "digest": "sha256:eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"
                },
                {
                    "name": "YumuStudio-2.0.3-macos-arm64.dmg",
                    "size": 88000000,
                    "browser_download_url": "https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/YumuStudio-2.0.3-macos-arm64.dmg",
                    "digest": "sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"
                },
                {
                    "name": "SHA256SUMS.txt",
                    "size": 256,
                    "browser_download_url": "https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/SHA256SUMS.txt"
                }
            ]
        })";

        QString err;
        const AppReleaseInfo info = AppUpdateChecker::parseReleaseJson(json, false, {}, &err);
        QVERIFY(err.isEmpty());
        QCOMPARE(info.tagName, QStringLiteral("v2.0.3"));
        QCOMPARE(info.version, QStringLiteral("2.0.3"));
        QCOMPARE(info.releaseNotes, QStringLiteral("## Changes\n- In-app updater"));
#ifdef Q_OS_MACOS
        QCOMPARE(info.assetName, QStringLiteral("YumuStudio-2.0.3-macos-arm64.dmg"));
        QCOMPARE(info.assetSize, qint64(88000000));
        QCOMPARE(info.isPortableAsset, false);
        QCOMPARE(info.expectedSha256,
                 QStringLiteral("cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"));
#else
        QCOMPARE(info.assetName, QStringLiteral("YumuStudio-2.0.3-Setup.exe"));
        QCOMPARE(info.assetSize, qint64(94371840));
        QCOMPARE(info.isPortableAsset, false);
        QCOMPARE(info.expectedSha256,
                 QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
#endif
        QCOMPARE(info.checksumsUrl,
                 QStringLiteral("https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/SHA256SUMS.txt"));
        QVERIFY(info.hasDownloadableAsset());
        QVERIFY(info.hasSha256Source());
    }

void AppUpdateTest::parseReleaseJsonPortableModeAndUntrustedHostRejected()
    {
        const QByteArray json = R"({
            "tag_name": "v2.0.3",
            "html_url": "https://github.com/Tim0phy/YumuStudio/releases/tag/v2.0.3",
            "body": "Notes",
            "assets": [
                {
                    "name": "YumuStudio-2.0.3-Portable.zip",
                    "size": 1000,
                    "browser_download_url": "https://evil.example.com/YumuStudio-2.0.3-Portable.zip"
                },
                {
                    "name": "YumuStudio-2.0.3-Portable.zip",
                    "size": 2000,
                    "browser_download_url": "https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/YumuStudio-2.0.3-Portable.zip"
                }
            ]
        })";

        QString err;
        const AppReleaseInfo info = AppUpdateChecker::parseReleaseJson(json, true, {}, &err);
        QVERIFY(err.isEmpty());
#ifdef Q_OS_MACOS
        QCOMPARE(info.isPortableAsset, false);
        QVERIFY(!info.hasDownloadableAsset());
#else
        QCOMPARE(info.isPortableAsset, true);
        QCOMPARE(info.assetSize, qint64(2000));
        QCOMPARE(info.assetUrl,
                 QStringLiteral("https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/YumuStudio-2.0.3-Portable.zip"));
#endif
    }

void AppUpdateTest::parseSha256FromChecksums()
    {
        const QByteArray sums =
            "# Release hashes\n"
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef *./YumuStudio-2.0.3-Setup.exe\n"
            "FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210  YumuStudio-2.0.3-Portable.zip\n";

        QCOMPARE(AppUpdateChecker::parseSha256FromChecksums(sums, QStringLiteral("YumuStudio-2.0.3-Setup.exe")),
                 QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
        QCOMPARE(AppUpdateChecker::parseSha256FromChecksums(sums, QStringLiteral("YumuStudio-2.0.3-Portable.zip")),
                 QStringLiteral("fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"));
        QVERIFY(AppUpdateChecker::parseSha256FromChecksums(sums, QStringLiteral("other.exe")).isEmpty());

        const QByteArray singleHash = "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789\n";
        QCOMPARE(AppUpdateChecker::parseSha256FromChecksums(singleHash, QStringLiteral("YumuStudio-2.0.3-Setup.exe")),
                 QStringLiteral("abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"));
    }

void AppUpdateTest::portableUpdaterPreservesUserData()
    {
#ifndef Q_OS_WIN
        QSKIP("yumu-updater is Windows-only");
#else
        const QString updaterPath = QStringLiteral(YUMU_UPDATER_BIN);
        QVERIFY2(QFileInfo::exists(updaterPath), qPrintable(updaterPath));

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString src = temp.filePath(QStringLiteral("src"));
        const QString dst = temp.filePath(QStringLiteral("dst"));

        QVERIFY(writeTextFile(dst + QStringLiteral("/YumuStudio.exe"), "old-exe"));
        QVERIFY(writeTextFile(dst + QStringLiteral("/bin/ffmpeg.exe"), "old-ffmpeg"));
        QVERIFY(writeTextFile(dst + QStringLiteral("/portable.flag"), ""));
        QVERIFY(writeTextFile(dst + QStringLiteral("/config/settings.ini"), "user-settings"));
        QVERIFY(writeTextFile(dst + QStringLiteral("/engines/transcribe.dll"), "user-engine"));
        QVERIFY(writeTextFile(dst + QStringLiteral("/models/ggml.bin"), "user-model"));

        QVERIFY(writeTextFile(src + QStringLiteral("/YumuStudio.exe"), "new-exe"));
        QVERIFY(writeTextFile(src + QStringLiteral("/bin/ffmpeg.exe"), "new-ffmpeg"));
        QVERIFY(writeTextFile(src + QStringLiteral("/new_file.txt"), "new-file"));
        QVERIFY(writeTextFile(src + QStringLiteral("/portable.flag"), "should-not-overwrite"));
        QVERIFY(writeTextFile(src + QStringLiteral("/config/settings.ini"), "blank-settings"));
        QVERIFY(writeTextFile(src + QStringLiteral("/engines/transcribe.dll"), "blank-engine"));
        QVERIFY(writeTextFile(src + QStringLiteral("/models/ggml.bin"), "blank-model"));

        QProcess proc;
        proc.start(updaterPath, {
            QStringLiteral("--pid"), QStringLiteral("0"),
            QStringLiteral("--source"), QDir::toNativeSeparators(src),
            QStringLiteral("--target"), QDir::toNativeSeparators(dst),
        });
        QVERIFY(proc.waitForStarted(5000));
        QVERIFY(proc.waitForFinished(15000));
        QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(proc.exitCode(), 0);

        QCOMPARE(readTextFile(dst + QStringLiteral("/YumuStudio.exe")), QByteArray("new-exe"));
        QCOMPARE(readTextFile(dst + QStringLiteral("/bin/ffmpeg.exe")), QByteArray("new-ffmpeg"));
        QCOMPARE(readTextFile(dst + QStringLiteral("/new_file.txt")), QByteArray("new-file"));

        QCOMPARE(readTextFile(dst + QStringLiteral("/portable.flag")), QByteArray(""));
        QCOMPARE(readTextFile(dst + QStringLiteral("/config/settings.ini")), QByteArray("user-settings"));
        QCOMPARE(readTextFile(dst + QStringLiteral("/engines/transcribe.dll")), QByteArray("user-engine"));
        QCOMPARE(readTextFile(dst + QStringLiteral("/models/ggml.bin")), QByteArray("user-model"));
#endif
    }

void AppUpdateTest::installerRejectsUntrustedOrIncompleteReleases()
    {
        AppUpdateInstaller installer;
        QSignalSpy spy(&installer, &AppUpdateInstaller::finished);

        auto baseRelease = [] {
            AppReleaseInfo r;
            r.tagName = QStringLiteral("v2.0.3");
            r.version = QStringLiteral("2.0.3");
            r.assetName = QStringLiteral("YumuStudio-2.0.3-Setup.exe");
            r.assetUrl = QStringLiteral("https://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/YumuStudio-2.0.3-Setup.exe");
            r.expectedSha256 = QStringLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
            return r;
        };

        // Untrusted host
        {
            AppReleaseInfo r = baseRelease();
            r.assetUrl = QStringLiteral("https://evil.example.com/YumuStudio-2.0.3-Setup.exe");
            installer.startInstall(r);
            QCOMPARE(spy.count(), 1);
            QCOMPARE(spy.last().at(0).toBool(), false);
            QVERIFY(!installer.isBusy());
        }

        // Non-HTTPS URL
        {
            AppReleaseInfo r = baseRelease();
            r.assetUrl = QStringLiteral("http://github.com/Tim0phy/YumuStudio/releases/download/v2.0.3/YumuStudio-2.0.3-Setup.exe");
            installer.startInstall(r);
            QCOMPARE(spy.count(), 2);
            QCOMPARE(spy.last().at(0).toBool(), false);
            QVERIFY(!installer.isBusy());
        }

        // Missing SHA-256 source
        {
            AppReleaseInfo r = baseRelease();
            r.expectedSha256.clear();
            r.checksumsUrl.clear();
            installer.startInstall(r);
            QCOMPARE(spy.count(), 3);
            QCOMPARE(spy.last().at(0).toBool(), false);
            QVERIFY(!installer.isBusy());
        }

        // Path-traversal asset filename
        {
            AppReleaseInfo r = baseRelease();
            r.assetName = QStringLiteral("../YumuStudio-2.0.3-Setup.exe");
            installer.startInstall(r);
            QCOMPARE(spy.count(), 4);
            QCOMPARE(spy.last().at(0).toBool(), false);
            QVERIFY(!installer.isBusy());
        }
    }

void AppUpdateTest::installerValidatesExtractedTreeAndPayloadDir()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());

        const QString flat = temp.filePath(QStringLiteral("flat"));
        QVERIFY(writeTextFile(flat + QStringLiteral("/YumuStudio.exe"), "exe"));
        QVERIFY(writeTextFile(flat + QStringLiteral("/bin/ffmpeg.exe"), "ffmpeg"));
        QVERIFY(AppUpdateInstaller::validateExtractedTree(flat));
        QCOMPARE(AppUpdateInstaller::findPortablePayloadDir(flat), QDir(flat).absolutePath());

        const QString nested = temp.filePath(QStringLiteral("nested"));
        QVERIFY(writeTextFile(nested + QStringLiteral("/YumuStudio_Portable/YumuStudio.exe"), "exe"));
        QVERIFY(AppUpdateInstaller::validateExtractedTree(nested));
        QCOMPARE(AppUpdateInstaller::findPortablePayloadDir(nested),
                 QDir(nested + QStringLiteral("/YumuStudio_Portable")).absolutePath());

        const QString empty = temp.filePath(QStringLiteral("empty"));
        QVERIFY(QDir().mkpath(empty));
        QVERIFY(AppUpdateInstaller::validateExtractedTree(empty));
        QVERIFY(AppUpdateInstaller::findPortablePayloadDir(empty).isEmpty());
    }

QTEST_MAIN(AppUpdateTest)
#include "tst_appupdate.moc"
