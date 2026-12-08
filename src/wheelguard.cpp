#include "wheelguard.h"

#include <QApplication>
#include <QComboBox>
#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QEvent>
#include <QWheelEvent>
#include <QWidget>

namespace {

class WheelGuard : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject *obj, QEvent *event) override {
        if (event->type() != QEvent::Wheel) return false;
        auto *widget = qobject_cast<QWidget *>(obj);
        if (!widget) return false;

        // Menus and spin boxes: scrolling must never rewrite the value.
        // (QAbstractSlider is deliberately excluded: wheel-scrubbing a
        // slider is a deliberate gesture and stays intact.)
        const bool guarded = qobject_cast<QComboBox *>(widget)
                          || qobject_cast<QAbstractSpinBox *>(widget);
        if (!guarded) return false;

        // Scrollbars are QAbstractSlider descendants, never combos/spinboxes,
        // so they fall through untouched.

        auto *wheel = static_cast<QWheelEvent *>(event);
        QWidget *p = widget->parentWidget();
        while (p) {
            if (auto *area = qobject_cast<QAbstractScrollArea *>(p)) {
                // Re-deliver to the scroll area's viewport: the viewport's
                // event path is what actually drives QScrollArea scrolling.
                QWidget *target = area->viewport();
                if (!target) target = area;
                QWheelEvent forwarded(target->mapFromGlobal(wheel->globalPosition().toPoint()),
                                      wheel->globalPosition(),
                                      wheel->pixelDelta(),
                                      wheel->angleDelta(),
                                      wheel->buttons(),
                                      wheel->modifiers(),
                                      wheel->phase(),
                                      wheel->inverted(),
                                      wheel->source());
                QApplication::sendEvent(target, &forwarded);
                return true;
            }
            p = p->parentWidget();
        }
        return true; // no scroll area (e.g. modal dialog): swallow the wheel
    }
};

} // namespace

void installWheelGuard() {
    qApp->installEventFilter(new WheelGuard(qApp));
}
