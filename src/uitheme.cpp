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
        QColor border, borderSoft, inputBorder;
        QColor accent, accentHover, accentPressed;
        QColor pillBg, pillBorder;
        QColor navActiveBg, navActiveBorder, navActiveText;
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
        // Apple-inspired neutral surfaces, one system-blue accent.
        t.windowBg   = "#F4F4F6"; t.topBarBg  = "#FAFAFC";
        t.panelBg    = "#FFFFFF"; t.panelHover = "#F0F0F3";
        t.inputBg    = "#FFFFFF"; t.timelineBg = "#F8F8FA";
        t.border     = "#E2E2E7"; t.borderSoft = "#ECECF1"; t.inputBorder = "#D6D6DE";
        t.accent     = "#0A84FF"; t.accentHover = "#0070E0"; t.accentPressed = "#005FC0";
        t.pillBg       = "#E9F2FF"; t.pillBorder = "#C9E0FF";
        t.navActiveBg = "#E9F2FF"; t.navActiveBorder = "#C9E0FF"; t.navActiveText = "#0066CC";
        t.text       = "#1D1D1F"; t.textSecond = "#6E6E73"; t.textMuted = "#8E8E93";
        t.danger     = "#FF3B30"; t.dangerBg = "#FFF1F0"; t.dangerBgHover = "#FFE3E1";
        t.dangerText = "#C81E1E"; t.dangerBorder = "#FFC9C6";
        t.dangerHover = "#A93226"; t.dangerPressed = "#922B21";
        t.success    = "#248A3D"; t.successBorder = "#BCE8C6"; t.successBg = "#EAF5EC";
        t.warning    = "#C77700";
        t.wave       = "#8E8E93"; t.wavePlayed = "#0A84FF"; t.grid = "#E2E2E7";
        t.menuBg     = "#FFFFFF"; t.menuItem = "#1D1D1F";
        t.menuItemSelectedBg = "#E9F2FF"; t.menuItemSelectedText = "#0066CC";
        t.tooltipBg  = "#1D1D1F"; t.tooltipText = "#FFFFFF";
        t.scrollHandle = "#C7C7CC"; t.scrollHandleHover = "#8E8E93";
        t.popoverBg  = QColor(29, 29, 31, 245); t.popoverText = "#FFFFFF";
        return t;
    }

    Tokens makeDark() {
        Tokens t;
        t.windowBg   = "#151517"; t.topBarBg  = "#1C1C1F";
        t.panelBg    = "#202024"; t.panelHover = "#2A2A2F";
        t.inputBg    = "#26262B"; t.timelineBg = "#18181B";
        t.border     = "#34343A"; t.borderSoft = "#29292E"; t.inputBorder = "#44444C";
        t.accent     = "#0A84FF"; t.accentHover = "#3D9BFF"; t.accentPressed = "#006EDB";
        t.pillBg     = "#17314D"; t.pillBorder = "#274D73";
        t.navActiveBg = "#1B334D"; t.navActiveBorder = "#274D73"; t.navActiveText = "#64B5FF";
        t.text       = "#F5F5F7"; t.textSecond = "#A1A1A6"; t.textMuted = "#6E6E73";
        t.danger     = "#FF453A"; t.dangerBg = "#3A2320"; t.dangerBgHover = "#4A2C28";
        t.dangerText = "#FFCDD2"; t.dangerBorder = "#6B3A36";
        t.dangerHover = "#E0847C"; t.dangerPressed = "#D06F68";
        t.success    = "#30D158"; t.successBorder = "#295A35"; t.successBg = "#31452F";
        t.warning    = "#FFD60A";
        t.wave       = "#636366"; t.wavePlayed = "#64B5FF"; t.grid = "#34343A";
        t.menuBg     = "#252529"; t.menuItem = "#F5F5F7";
        t.menuItemSelectedBg = "#1B334D"; t.menuItemSelectedText = "#64B5FF";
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
        const QHash<QString, QColor> map = {
            {"windowBg", t.windowBg}, {"topBarBg", t.topBarBg},
            {"panelBg", t.panelBg}, {"panelHover", t.panelHover},
            {"inputBg", t.inputBg}, {"timelineBg", t.timelineBg},
            {"border", t.border}, {"borderSoft", t.borderSoft},
            {"inputBorder", t.inputBorder},
            {"accent", t.accent}, {"accentHover", t.accentHover},
            {"accentPressed", t.accentPressed},
            {"pillBg", t.pillBg}, {"pillBorder", t.pillBorder},
            {"navActiveBg", t.navActiveBg}, {"navActiveBorder", t.navActiveBorder},
            {"navActiveText", t.navActiveText},
            {"text", t.text}, {"textSecond", t.textSecond}, {"textMuted", t.textMuted},
            {"danger", t.danger}, {"dangerBg", t.dangerBg},
            {"dangerBgHover", t.dangerBgHover}, {"dangerText", t.dangerText},
            {"dangerBorder", t.dangerBorder},
            {"dangerHover", t.dangerHover}, {"dangerPressed", t.dangerPressed},
            {"success", t.success}, {"successBorder", t.successBorder}, {"successBg", t.successBg},
            {"warning", t.warning},
            {"menuBg", t.menuBg}, {"menuItem", t.menuItem},
            {"menuItemSelectedBg", t.menuItemSelectedBg},
            {"menuItemSelectedText", t.menuItemSelectedText},
            {"tooltipBg", t.tooltipBg}, {"tooltipText", t.tooltipText},
            {"scrollHandle", t.scrollHandle}, {"scrollHandleHover", t.scrollHandleHover}
        };
        for (auto it = map.constBegin(); it != map.constEnd(); ++it)
            qss.replace(QStringLiteral("%") + it.key() + QStringLiteral("%"), it.value().name(QColor::HexRgb));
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
