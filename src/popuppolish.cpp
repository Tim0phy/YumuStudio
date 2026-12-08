#include "popuppolish.h"

#include <QApplication>
#include <QEvent>
#include <QMenu>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QWidget>

namespace PopupPolish {
namespace {

// Fusion reports SH_ComboBox_Popup == true for non-editable combo boxes,
// which turns the popup into a menu-style surface: maxVisibleItems is ignored,
// all rows are laid out (clamped only to the screen height), no scrollbar is
// shown, and QComboBoxPrivateContainer paints an opaque rectangular panel
// behind the (rounded) view. Force the classic list behaviour instead:
// capped height via maxVisibleItems, a real scrollbar, no square panel paint.
class ComboPopupStyle : public QProxyStyle {
public:
    using QProxyStyle::QProxyStyle;

    int styleHint(StyleHint hint, const QStyleOption *option = nullptr,
                  const QWidget *widget = nullptr,
                  QStyleHintReturn *returnData = nullptr) const override {
        if (hint == SH_ComboBox_Popup || hint == SH_ComboBox_PopupFrameStyle)
            return 0;
        return QProxyStyle::styleHint(hint, option, widget, returnData);
    }
};

// Menu popups and combo-box popup containers are top-level windows created
// lazily, after the Polish event runs. On Windows, per-pixel translucency is
// only honoured for frameless windows, so the frameless hint must be set before
// the native window is created — Polish is the last hook early enough for that.
// Without this the popup stays opaque and its square corners show through
// around the rounded QSS corners.
class PopupTranslucencyFilter : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject *obj, QEvent *event) override {
        const QEvent::Type t = event->type();
        if (t != QEvent::Polish && t != QEvent::Show)
            return false;
        if (!isPopupWindow(obj))
            return false;
        if (t == QEvent::Polish) {
            auto *window = static_cast<QWidget *>(obj);
            window->setAttribute(Qt::WA_TranslucentBackground, true);
            window->setAttribute(Qt::WA_NoSystemBackground, true);
            window->setWindowFlags(window->windowFlags()
                                   | Qt::FramelessWindowHint
                                   | Qt::NoDropShadowWindowHint);
        } else { // QEvent::Show
            // The window is about to go on screen; paint the whole content
            // synchronously now so the compositor never samples the window
            // before its first frame exists (prevents a 1-frame flash of the
            // backing store on open).
            static_cast<QWidget *>(obj)->repaint();
        }
        return false;
    }

private:
    static bool isPopupWindow(QObject *obj) {
        const bool isComboPopup =
            qstrcmp(obj->metaObject()->className(), "QComboBoxPrivateContainer") == 0;
        return isComboPopup || qobject_cast<QMenu *>(obj) != nullptr;
    }
};

} // namespace

void install(QApplication &app) {
    // QComboBox::showPopup() only plays its scroll-open effect when the style
    // reports a non-"popup" combo hint (which ComboPopupStyle now forces). The
    // 150 ms qScrollEffect reveals the popup by scrolling its content into
    // view, and during those frames the translucent rounded corners flash
    // their opaque square backdrop — exactly the artefact we fixed. Menus on
    // Windows/macOS open instantly; combo lists should too (they are
    // high-frequency UI).
    QApplication::setEffectEnabled(Qt::UI_AnimateCombo, false);
    // Same class of problem for menus: never let the platform/DWM expand or
    // fade a popup in — the window must arrive fully painted in one frame.
    QApplication::setEffectEnabled(Qt::UI_AnimateMenu, false);
    QApplication::setEffectEnabled(Qt::UI_FadeMenu, false);

    // Keep Fusion as the base style; only the two combo-popup hints change.
    app.setStyle(new ComboPopupStyle(QStyleFactory::create("Fusion")));
    app.installEventFilter(new PopupTranslucencyFilter(&app));
}

} // namespace PopupPolish
