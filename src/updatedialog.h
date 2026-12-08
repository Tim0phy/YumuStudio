#pragma once
#include "appupdatechecker.h"
#include <QDialog>

class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;

class UpdateDialog : public QDialog {
    Q_OBJECT
public:
    explicit UpdateDialog(QWidget *parent = nullptr);

    void setRelease(const AppReleaseInfo &release);
    void setInstalling(bool installing);
    void setProgress(int percent, const QString &status);
    void showError(const QString &message);

signals:
    void installRequested(const AppReleaseInfo &release);
    void skipRequested(const QString &tagName);
    void cancelRequested();

protected:
    void reject() override;

private:
    void refreshButtons();

    AppReleaseInfo m_release;
    bool m_installing = false;

    QLabel *m_titleLabel = nullptr;
    QLabel *m_versionLabel = nullptr;
    QLabel *m_packageLabel = nullptr;
    QPlainTextEdit *m_notesEdit = nullptr;
    QProgressBar *m_progressBar = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_errorLabel = nullptr;

    QPushButton *m_installBtn = nullptr;
    QPushButton *m_openPageBtn = nullptr;
    QPushButton *m_skipBtn = nullptr;
    QPushButton *m_laterBtn = nullptr;
};
