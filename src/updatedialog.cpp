#include "updatedialog.h"
#include "uitheme.h"
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

namespace {
QString formatPackageSummary(const AppReleaseInfo &release) {
    const QString mode = release.isPortableAsset
        ? QObject::tr("Portable package")
        : QObject::tr("Windows installer");
    if (release.assetName.isEmpty()) return {};
    if (release.assetSize > 0) {
        const QString mb = QString::number(double(release.assetSize) / (1024.0 * 1024.0), 'f', 1);
        return QStringLiteral("%1 · %2 (%3 MB)").arg(mode, release.assetName, mb);
    }
    return QStringLiteral("%1 · %2").arg(mode, release.assetName);
}
} // namespace

UpdateDialog::UpdateDialog(QWidget *parent) : QDialog(parent) {
    setWindowTitle(tr("Software Update"));
    setModal(true);
    setMinimumSize(500, 420);
    resize(540, 460);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(24, 22, 24, 20);
    root->setSpacing(14);

    m_titleLabel = new QLabel(tr("Update available"), this);
    m_titleLabel->setObjectName(QStringLiteral("pageTitleSmall"));
    root->addWidget(m_titleLabel);

    m_versionLabel = new QLabel(this);
    m_versionLabel->setObjectName(QStringLiteral("rowTitle"));
    root->addWidget(m_versionLabel);

    m_packageLabel = new QLabel(this);
    m_packageLabel->setObjectName(QStringLiteral("secondaryText"));
    m_packageLabel->setWordWrap(true);
    root->addWidget(m_packageLabel);

    auto *notesCard = new QFrame(this);
    notesCard->setObjectName(QStringLiteral("surfaceCard"));
    auto *notesLay = new QVBoxLayout(notesCard);
    notesLay->setContentsMargins(12, 10, 12, 10);
    notesLay->setSpacing(6);

    auto *notesHeading = new QLabel(tr("Release notes"), notesCard);
    notesHeading->setObjectName(QStringLiteral("sectionLabel"));
    notesLay->addWidget(notesHeading);

    m_notesEdit = new QPlainTextEdit(notesCard);
    m_notesEdit->setReadOnly(true);
    m_notesEdit->setFrameShape(QFrame::NoFrame);
    notesLay->addWidget(m_notesEdit, 1);
    root->addWidget(notesCard, 1);

    m_progressBar = new QProgressBar(this);
    m_progressBar->setRange(0, 100);
    m_progressBar->setTextVisible(false);
    m_progressBar->hide();
    root->addWidget(m_progressBar);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("secondaryText"));
    m_statusLabel->setWordWrap(true);
    m_statusLabel->hide();
    root->addWidget(m_statusLabel);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                    .arg(UiTheme::hex(UiTheme::danger())));
    m_errorLabel->hide();
    root->addWidget(m_errorLabel);

    auto *actions = new QHBoxLayout;
    actions->setSpacing(8);

    m_skipBtn = new QPushButton(tr("Skip this version"), this);
    m_skipBtn->setObjectName(QStringLiteral("quietButton"));
    actions->addWidget(m_skipBtn);

    m_openPageBtn = new QPushButton(tr("Release page"), this);
    m_openPageBtn->setObjectName(QStringLiteral("secondaryButton"));
    actions->addWidget(m_openPageBtn);

    actions->addStretch();

    m_laterBtn = new QPushButton(tr("Later"), this);
    m_laterBtn->setObjectName(QStringLiteral("secondaryButton"));
    actions->addWidget(m_laterBtn);

    m_installBtn = new QPushButton(tr("Download & Install"), this);
    m_installBtn->setObjectName(QStringLiteral("primaryButton"));
    m_installBtn->setDefault(true);
    actions->addWidget(m_installBtn);

    root->addLayout(actions);

    connect(m_installBtn, &QPushButton::clicked, this, [this] {
        m_errorLabel->hide();
        emit installRequested(m_release);
    });
    connect(m_openPageBtn, &QPushButton::clicked, this, [this] {
        if (!m_release.releaseUrl.isEmpty())
            QDesktopServices::openUrl(QUrl(m_release.releaseUrl));
    });
    connect(m_skipBtn, &QPushButton::clicked, this, [this] {
        emit skipRequested(m_release.tagName);
        accept();
    });
    connect(m_laterBtn, &QPushButton::clicked, this, [this] {
        if (m_installing) emit cancelRequested();
        else QDialog::reject();
    });
}

void UpdateDialog::setRelease(const AppReleaseInfo &release) {
    m_release = release;
    const QString shownLatest = release.tagName.isEmpty() ? release.version : release.tagName;
    m_versionLabel->setText(tr("Version %1 → %2").arg(QStringLiteral(APP_VERSION), shownLatest));

    const bool canAutoInstall = release.hasDownloadableAsset() && release.hasSha256Source();
    if (canAutoInstall) {
        m_packageLabel->setText(formatPackageSummary(release));
    } else {
        m_packageLabel->setText(
            tr("Automatic installation is unavailable for this release. Open the release page to download it manually."));
    }

    m_notesEdit->setPlainText(release.releaseNotes.trimmed().isEmpty()
                                  ? tr("No release notes provided.")
                                  : release.releaseNotes.trimmed());
    m_errorLabel->hide();
    refreshButtons();
}

void UpdateDialog::setInstalling(bool installing) {
    m_installing = installing;
    m_progressBar->setVisible(installing);
    m_statusLabel->setVisible(installing);
    if (installing) {
        m_errorLabel->hide();
        m_progressBar->setRange(0, 0);
        m_statusLabel->setText(tr("Preparing update…"));
    }
    refreshButtons();
}

void UpdateDialog::setProgress(int percent, const QString &status) {
    if (!m_installing) return;
    if (percent < 0) {
        m_progressBar->setRange(0, 0);
    } else {
        m_progressBar->setRange(0, 100);
        m_progressBar->setValue(qBound(0, percent, 100));
    }
    m_statusLabel->setText(status);
}

void UpdateDialog::showError(const QString &message) {
    setInstalling(false);
    m_errorLabel->setText(message);
    m_errorLabel->show();
}

void UpdateDialog::reject() {
    if (m_installing) {
        emit cancelRequested();
        return;
    }
    QDialog::reject();
}

void UpdateDialog::refreshButtons() {
    const bool canAutoInstall = m_release.hasDownloadableAsset() && m_release.hasSha256Source();
    m_installBtn->setEnabled(!m_installing && canAutoInstall);
    m_skipBtn->setEnabled(!m_installing);
    m_openPageBtn->setEnabled(!m_installing && !m_release.releaseUrl.isEmpty());
    m_laterBtn->setText(m_installing ? tr("Cancel") : tr("Later"));
}
