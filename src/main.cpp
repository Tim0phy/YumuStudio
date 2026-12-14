#include <QApplication>
#include <QIcon>

#include "appconfig.h"
#include "mainwindow.h"
#include "popuppolish.h"
#include "wheelguard.h"
#include "uilanguage.h"
#include "uitheme.h"
#include "yumutooltip.h"

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setWindowIcon(QIcon(":/app.ico"));
    app.setApplicationName("Yumu Studio");
    app.setApplicationVersion(QStringLiteral(APP_VERSION));
    app.setOrganizationName("YumuStudio");

    AppConfig::instance().load();
    // Apply decode-device preference globally before any QMediaPlayer is
    // created. GPU: d3d11va chain; CPU: unset -> Qt default (software + fallback)
    {
        const bool hw = AppConfig::instance().preview.hardwarePreview;
        if (hw) {
#ifdef Q_OS_MACOS
            qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", "videotoolbox");
#else
            qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", "d3d11va,d3d12va,dxva2");
#endif
            qputenv("QT_DISABLE_HW_TEXTURES_CONVERSION", "0");
        } else {
            qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", ",");
            qputenv("QT_DISABLE_HW_TEXTURES_CONVERSION", "1");
        }
        qputenv("QT_FFMPEG_HW_ALLOW_PROFILE_MISMATCH", "0");
    }
    UiLanguage::installTranslator(&app);

    // Fusion base + popup fix (classic combo list, translucent menu windows).
    PopupPolish::install(app);
    // Wheel over a combo/spinbox must never rewrite its value; forward the
    // scroll to the surrounding scroll area so the page keeps scrolling.
    installWheelGuard();

    // Dark / light theme from persisted settings (Settings → Appearance).
    UiTheme::applyTheme(&app, AppConfig::instance().system.theme);
    // Self-drawn rounded tooltips replace the native rectangular ones.
    YumuToolTipFilter::installOn(&app);

    MainWindow w;
    w.show();
    return app.exec();
}
