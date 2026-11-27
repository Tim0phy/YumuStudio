#pragma once

#include <QObject>
#include <QString>

#include "backendcatalog.h"

class DownloadJob;
class QProcess;
class ReleaseResolver;

// Downloads and installs the two official transcribe.cpp native packages.
// Only one package operation is active at a time.
class BackendInstaller : public QObject {
    Q_OBJECT
public:
    explicit BackendInstaller(QObject *parent = nullptr);
    ~BackendInstaller() override;

    bool isBusy() const { return m_busy; }
    bool isBusy(const QString &variantId) const;
    static QString installLabel(const QString &variantId);

public slots:
    void install(const QString &variantId);
    void cancel();

signals:
    void progressDetailed(const QString &variantId, int percent, const QString &stage);
    void logLine(const QString &line);
    void finished(const QString &variantId, bool ok, const QString &message);

private:
    void resolveAsset();
    void download(const BackendAsset &asset);
    void extract();
    void finalize();
    void finish(bool ok, const QString &message);
    void cleanupFiles();
    bool runTar(const QStringList &arguments, QString *error);

    bool m_busy = false;
    bool m_cancelled = false;
    QString m_variantId;
    BackendSpec m_spec;
    BackendAsset m_asset;
    QString m_stagingDir;
    QString m_archivePath;
    ReleaseResolver *m_resolver = nullptr;
    DownloadJob *m_download = nullptr;
    QProcess *m_tar = nullptr;
};
