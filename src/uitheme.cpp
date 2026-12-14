#include "uitheme.h"
#include <QApplication>
#include <QPalette>
#include <QHash>
#include <QFile>
#include <QTextStream>

namespace UiTheme {
namespace {
    struct Tokens {
        QColor windowBg, topBarBg, panelBg, panelHover, inputBg, timelineBg;
        QColor sidebarBg, rowAlt;
        QColor border, borderSoft, inputBorder;
        QColor accent, accentHover, accentPressed;
        QColor pillBg, pillBorder;
        QColor navActiveBg, navActiveBorder, navActiveText;
        QString hairline, accentTint, accentTintStrong, trackFill;
        QColor  trackFillColor;
        QString scrollHandleCss, scrollHandleHoverCss;
        QColor text, textSecond, textMuted;
        QColor danger, dangerBg, dangerBgHover, dangerText, dangerBorder;
        QColor dangerHover, dangerPressed;
        QColor success, successBorder, successBg;
        QColor warning;
        QColor wave, wavePlayed, grid;
        QColor menuBg, menuItem, menuItemSelectedBg, menuItemSelectedText;
        QColor tooltipBg, tooltipText;
        QColor scrollHandle, scrollHandleHover;
        QColor popoverBg, popoverText;
    };

    Tokens makeLight() {
        Tokens t;
        // Apple "grouped" light: cool off-white canvas, white cards, hairlines.
        t.windowBg   = "#F5F5F7"; t.topBarBg  = "#FAFAFD"; t.sidebarBg = "#ECECF1";
        t.panelBg    = "#FFFFFF"; t.panelHover = "#F0F0F5"; t.rowAlt    = "#FAFAFC";
        t.inputBg    = "#FFFFFF"; t.timelineBg = "#ECECF1";
        t.border     = "#D9D9DE"; t.borderSoft = "#E6E6EB"; t.inputBorder = "#C8C8D0";
        t.hairline         = QStringLiteral("rgba(0, 0, 0, 0.10)");
        t.accentTint       = QStringLiteral("rgba(0, 122, 255, 0.12)");
        t.accentTintStrong = QStringLiteral("rgba(0, 122, 255, 0.22)");
        t.trackFill        = QStringLiteral("rgba(120, 120, 128, 0.13)");
        t.trackFillColor   = QColor(120, 120, 128, 33);
        t.scrollHandleCss      = QStringLiteral("rgba(0, 0, 0, 0.28)");
        t.scrollHandleHoverCss = QStringLiteral("rgba(0, 0, 0, 0.42)");
        t.accent     = "#007AFF"; t.accentHover = "#248AFF"; t.accentPressed = "#0060DF";
        t.pillBg       = "#E4EEFB"; t.pillBorder = "#C9E0FF";
        t.navActiveBg = "#E4EEFB"; t.navActiveBorder = "#C9E0FF"; t.navActiveText = "#0057D9";
        t.text       = "#1D1D1F"; t.textSecond = "#5F5F66"; t.textMuted = "#8E8E93";
        t.danger     = "#FF3B30"; t.dangerBg = "#FFF1F0"; t.dangerBgHover = "#FFE3E1";
        t.dangerText = "#C81E1E"; t.dangerBorder = "#FFC9C6";
        t.dangerHover = "#A93226"; t.dangerPressed = "#922B21";
        t.success    = "#248A3D"; t.successBorder = "#BCE8C6"; t.successBg = "#EAF5EC";
        t.warning    = "#C77700";
        t.wave       = "#8E8E93"; t.wavePlayed = "#007AFF"; t.grid = "#D9D9DE";
        t.menuBg     = "#FFFFFF"; t.menuItem = "#1D1D1F";
        t.menuItemSelectedBg = "#007AFF"; t.menuItemSelectedText = "#FFFFFF";
        t.tooltipBg  = "#1D1D1F"; t.tooltipText = "#FFFFFF";
        t.scrollHandle = "#C7C7CC"; t.scrollHandleHover = "#8E8E93";
        t.popoverBg  = QColor(29, 29, 31, 245); t.popoverText = "#FFFFFF";
        return t;
    }

    Tokens makeDark() {
        Tokens t;
        // Apple dark materials: deep neutral canvas, elevated cards, hairlines.
        t.windowBg   = "#1E1E21"; t.topBarBg  = "#232327"; t.sidebarBg = "#242429";
        t.panelBg    = "#28282E"; t.panelHover = "#32323A"; t.rowAlt    = "#232329";
        t.inputBg    = "#2D2D34"; t.timelineBg = "#1A1A1F";
        t.border     = "#37373E"; t.borderSoft = "#2E2E35"; t.inputBorder = "#47474F";
        t.hairline         = QStringLiteral("rgba(255, 255, 255, 0.09)");
        t.accentTint       = QStringLiteral("rgba(10, 132, 255, 0.24)");
        t.accentTintStrong = QStringLiteral("rgba(10, 132, 255, 0.36)");
        t.trackFill        = QStringLiteral("rgba(120, 120, 128, 0.24)");
        t.trackFillColor   = QColor(120, 120, 128, 61);
        t.scrollHandleCss      = QStringLiteral("rgba(255, 255, 255, 0.24)");
        t.scrollHandleHoverCss = QStringLiteral("rgba(255, 255, 255, 0.38)");
        t.accent     = "#0A84FF"; t.accentHover = "#3396FF"; t.accentPressed = "#0063CE";
        t.pillBg     = "#1C3A5C"; t.pillBorder = "#2C5378";
        t.navActiveBg = "#1E3A5C"; t.navActiveBorder = "#2C5378"; t.navActiveText = "#63B0FF";
        t.text       = "#F5F5F7"; t.textSecond = "#A2A2A7"; t.textMuted = "#6E6E73";
        t.danger     = "#FF453A"; t.dangerBg = "#3A2320"; t.dangerBgHover = "#4A2C28";
        t.dangerText = "#FFCDD2"; t.dangerBorder = "#6B3A36";
        t.dangerHover = "#E0847C"; t.dangerPressed = "#D06F68";
        t.success    = "#30D158"; t.successBorder = "#295A35"; t.successBg = "#31452F";
        t.warning    = "#FFD60A";
        t.wave       = "#636366"; t.wavePlayed = "#64B5FF"; t.grid = "#37373E";
        t.menuBg     = "#2C2C32"; t.menuItem = "#F5F5F7";
        t.menuItemSelectedBg = "#0A84FF"; t.menuItemSelectedText = "#FFFFFF";
        t.tooltipBg  = "#F5F5F7"; t.tooltipText = "#1D1D1F";
        t.scrollHandle = "#48484E"; t.scrollHandleHover = "#8E8E93";
        t.popoverBg  = QColor(37, 37, 41, 245); t.popoverText = "#F5F5F7";
        return t;
    }

    Mode g_mode = Mode::Dark;
    const Tokens &tok() {
        static const Tokens dark = makeDark();
        static const Tokens light = makeLight();
        return g_mode == Mode::Dark ? dark : light;
    }

    QString loadThemeTemplate() {
        QFile f(":/theme.qss");
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            return QString();
        QTextStream in(&f);
        in.setEncoding(QStringConverter::Utf8);
        return in.readAll();
    }

    QString interpolate(QString qss) {
        const Tokens &t = tok();
        const QHash<QString, QString> map = {
            {"windowBg", t.windowBg.name()}, {"topBarBg", t.topBarBg.name()},
            {"sidebarBg", t.sidebarBg.name()},
            {"panelBg", t.panelBg.name()}, {"panelHover", t.panelHover.name()},
            {"inputBg", t.inputBg.name()}, {"timelineBg", t.timelineBg.name()},
            {"rowAlt", t.rowAlt.name()},
            {"border", t.border.name()}, {"borderSoft", t.borderSoft.name()},
            {"inputBorder", t.inputBorder.name()},
            {"hairline", t.hairline},
            {"accentTint", t.accentTint}, {"accentTintStrong", t.accentTintStrong},
            {"trackFill", t.trackFill},
            {"accent", t.accent.name()}, {"accentHover", t.accentHover.name()},
            {"accentPressed", t.accentPressed.name()},
            {"pillBg", t.pillBg.name()}, {"pillBorder", t.pillBorder.name()},
            {"navActiveBg", t.navActiveBg.name()}, {"navActiveBorder", t.navActiveBorder.name()},
            {"navActiveText", t.navActiveText.name()},
            {"text", t.text.name()}, {"textSecond", t.textSecond.name()}, {"textMuted", t.textMuted.name()},
            {"danger", t.danger.name()}, {"dangerBg", t.dangerBg.name()},
            {"dangerBgHover", t.dangerBgHover.name()}, {"dangerText", t.dangerText.name()},
            {"dangerBorder", t.dangerBorder.name()},
            {"dangerHover", t.dangerHover.name()}, {"dangerPressed", t.dangerPressed.name()},
            {"success", t.success.name()}, {"successBorder", t.successBorder.name()}, {"successBg", t.successBg.name()},
            {"warning", t.warning.name()},
            {"menuBg", t.menuBg.name()}, {"menuItem", t.menuItem.name()},
            {"menuItemSelectedBg", t.menuItemSelectedBg.name()},
            {"menuItemSelectedText", t.menuItemSelectedText.name()},
            {"tooltipBg", t.tooltipBg.name()}, {"tooltipText", t.tooltipText.name()},
            {"scrollHandle", t.scrollHandleCss}, {"scrollHandleHover", t.scrollHandleHoverCss}
        };
        for (auto it = map.constBegin(); it != map.constEnd(); ++it)
            qss.replace(QStringLiteral("%") + it.key() + QStringLiteral("%"), it.value());
        return qss;
    }
}
void applyTheme(QApplication *app, Mode m) {
    g_mode = m;
    if (!app) return;
    const Tokens &t = tok();
    QPalette pal;
    pal.setColor(QPalette::Window, t.windowBg);
    pal.setColor(QPalette::WindowText, t.text);
    pal.setColor(QPalette::Base, t.inputBg);
    pal.setColor(QPalette::AlternateBase, t.panelBg);
    pal.setColor(QPalette::ToolTipBase, t.tooltipBg);
    pal.setColor(QPalette::ToolTipText, t.tooltipText);
    pal.setColor(QPalette::Text, t.text);
    pal.setColor(QPalette::Button, t.panelHover);
    pal.setColor(QPalette::ButtonText, t.text);
    pal.setColor(QPalette::Highlight, t.accent);
    pal.setColor(QPalette::HighlightedText, QColor(255, 255, 255));
    pal.setColor(QPalette::Disabled, QPalette::Text, t.textMuted);
    app->setPalette(pal);
    app->setStyleSheet(styleSheet());
}
void applyTheme(QApplication *app, const QString &name) {
    applyTheme(app, name.compare("light", Qt::CaseInsensitive) == 0 ? Mode::Light : Mode::Dark);
}
Mode mode() { return g_mode; }
bool isDark() { return g_mode == Mode::Dark; }
QColor windowBg()  { return tok().windowBg; }
QColor topBarBg()  { return tok().topBarBg; }
QColor panelBg()   { return tok().panelBg; }
QColor panelHover(){ return tok().panelHover; }
QColor inputBg()   { return tok().inputBg; }
QColor timelineBg(){ return tok().timelineBg; }
QColor sidebarBg() { return tok().sidebarBg; }
QColor rowAlt()    { return tok().rowAlt; }
QString hairline()         { return tok().hairline; }
QString accentTint()       { return tok().accentTint; }
QString accentTintStrong() { return tok().accentTintStrong; }
QString trackFill()        { return tok().trackFill; }
QColor  trackFillColor()   { return tok().trackFillColor; }
QString scrollHandleCss()      { return tok().scrollHandleCss; }
QString scrollHandleHoverCss() { return tok().scrollHandleHoverCss; }
QColor border()      { return tok().border; }
QColor borderSoft()  { return tok().borderSoft; }
QColor inputBorder() { return tok().inputBorder; }
QColor accent()         { return tok().accent; }
QColor accentHover()    { return tok().accentHover; }
QColor accentPressed()  { return tok().accentPressed; }
QColor pillBg()         { return tok().pillBg; }
QColor pillBorder()     { return tok().pillBorder; }
QColor navActiveBg()    { return tok().navActiveBg; }
QColor navActiveBorder(){ return tok().navActiveBorder; }
QColor navActiveText()  { return tok().navActiveText; }
QColor text()       { return tok().text; }
QColor textSecond() { return tok().textSecond; }
QColor textMuted()  { return tok().textMuted; }
QColor danger()        { return tok().danger; }
QColor dangerBg()      { return tok().dangerBg; }
QColor dangerBgHover() { return tok().dangerBgHover; }
QColor dangerText()    { return tok().dangerText; }
QColor dangerBorder()  { return tok().dangerBorder; }
QColor dangerHover()   { return tok().dangerHover; }
QColor dangerPressed() { return tok().dangerPressed; }
QColor success()       { return tok().success; }
QColor successBorder() { return tok().successBorder; }
QColor successBg()     { return tok().successBg; }
QColor warning()       { return tok().warning; }
QColor wave()       { return tok().wave; }
QColor wavePlayed() { return tok().wavePlayed; }
QColor grid()       { return tok().grid; }
QColor menuBg()               { return tok().menuBg; }
QColor menuItem()             { return tok().menuItem; }
QColor menuItemSelectedBg()   { return tok().menuItemSelectedBg; }
QColor menuItemSelectedText() { return tok().menuItemSelectedText; }
QColor tooltipBg()            { return tok().tooltipBg; }
QColor tooltipText()          { return tok().tooltipText; }
QColor scrollHandle()         { return tok().scrollHandle; }
QColor scrollHandleHover()    { return tok().scrollHandleHover; }
QColor popoverBg()            { return tok().popoverBg; }
QColor popoverText()          { return tok().popoverText; }
QString styleSheet() {
    QString tmpl = loadThemeTemplate();
    if (tmpl.isEmpty())
        return QString(); // fallback: empty stylesheet
    return interpolate(tmpl);
}
} // namespace UiTheme
