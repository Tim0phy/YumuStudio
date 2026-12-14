#include "stackanimator.h"
#include "springanimation.h"

#include <QStackedWidget>
#include <QWidget>
#include <QPixmap>
#include <QPainter>
#include <QPointer>

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace {

// Full-surface overlay that holds a snapshot of the outgoing state while the
// incoming page is already in place underneath. Animating the snapshot's
// opacity (and a small horizontal drift) away reveals the new page. Because
// the snapshot can be re-taken at any moment (grab() includes the overlay
// itself), an interrupted transition always resumes smoothly.
class SnapshotOverlay final : public QWidget {
public:
    SnapshotOverlay(QWidget *parent, const QPixmap &snapshot,
                    StackAnimator::Direction direction)
        : QWidget(parent), m_snapshot(snapshot), m_direction(direction)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setFocusPolicy(Qt::NoFocus);
    }

    void setProgress(qreal t) { // 0 → fully visible snapshot, 1 → gone
        m_progress = qBound(0.0, t, 1.0);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        if (m_snapshot.isNull()) return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const qreal opacity = 1.0 - m_progress;
        if (opacity <= 0.001) return;

        // Slight trailing drift so the old page appears to ease away.
        int dist = 18;
        if (width() > 1000) dist = 26;
        qreal dx = 0;
        if (m_direction == StackAnimator::Direction::FromRight) dx = -m_progress * dist;
        else if (m_direction == StackAnimator::Direction::FromLeft) dx = m_progress * dist;

        painter.setOpacity(opacity);
        painter.drawPixmap(QRect(int(dx), 0, width(), height()), m_snapshot);
    }

private:
    QPixmap m_snapshot;
    StackAnimator::Direction m_direction = StackAnimator::Direction::FromRight;
    qreal m_progress = 0.0;
};

void removeExistingOverlay(QStackedWidget *stack)
{
    for (QObject *child : stack->children()) {
        if (auto *existing = dynamic_cast<SnapshotOverlay *>(child)) {
            existing->deleteLater();
            break;
        }
    }
}

bool startTransition(QStackedWidget *stack, int newIndex,
                     StackAnimator::Direction direction)
{
    if (!stack) return false;
    if (newIndex < 0 || newIndex >= stack->count()) return false;

    const int currentIndex = stack->currentIndex();
    if (currentIndex == newIndex) return false;
    if (!stack->isVisible()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    const QSize size = stack->size();
    if (size.isEmpty()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    if (!StackAnimator::animationsEnabled()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    QWidget *next = stack->widget(newIndex);
    if (!next) {
        stack->setCurrentIndex(newIndex);
        return false;
    }
    next->resize(size);
    next->ensurePolished();

    // Snapshot the *current* composited state (includes any in-flight
    // overlay, so interrupting mid-transition never pops).
    const QPixmap before = stack->grab();

    removeExistingOverlay(stack);
    stack->setCurrentIndex(newIndex);   // new page is live underneath

    if (before.isNull()) return true;   // nothing to fade from; switch happened

    auto *overlay = new SnapshotOverlay(stack, before, direction);
    overlay->setGeometry(stack->rect());
    overlay->show();
    overlay->raise();

    QPointer<QStackedWidget> guard(stack);
    Spring::animate(overlay, 0.0, 1.0,
        [overlay](qreal v) { overlay->setProgress(v); },
        [guard, overlay]() {
            overlay->deleteLater();
            if (guard) guard->update();
        },
        Spring::Preset::Default);
    return true;
}

} // namespace

namespace StackAnimator {

bool animationsEnabled()
{
#ifdef Q_OS_WIN
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) return enabled != FALSE;
#elif defined(Q_OS_MACOS)
    CFPropertyListRef val = CFPreferencesCopyAppValue(CFSTR("reduceMotion"),
                                                      CFSTR("com.apple.universalaccess"));
    if (val) {
        const bool reduce = (CFGetTypeID(val) == CFBooleanGetTypeID())
            && CFBooleanGetValue(static_cast<CFBooleanRef>(val));
        CFRelease(val);
        if (reduce) return false;
    }
#endif
    return true;
}

bool animate(QStackedWidget *stack, int newIndex, int /*duration*/, Direction dir)
{
    return startTransition(stack, newIndex, dir);
}

bool fadeIn(QStackedWidget *stack, int newIndex, int /*duration*/)
{
    return startTransition(stack, newIndex, Direction::FadeOnly);
}

} // namespace StackAnimator
