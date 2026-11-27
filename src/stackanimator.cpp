#include "stackanimator.h"

#include <QApplication>
#include <QEasingCurve>
#include <QPainter>
#include <QPointer>
#include <QStackedWidget>
#include <QVariantAnimation>

#include <functional>
#include <utility>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

bool animationsEnabled()
{
#ifdef Q_OS_WIN
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) return enabled != FALSE;
#endif
    return true;
}

class FadeOverlay final : public QWidget {
public:
    FadeOverlay(QWidget *parent, const QPixmap &from, const QPixmap &to)
        : QWidget(parent), m_from(from), m_to(to) {
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
    }

    void setDirection(StackAnimator::Direction direction) { m_direction = direction; }

    void setProgress(qreal progress) {
        m_progress = qBound(0.0, progress, 1.0);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        if (m_from.isNull() && m_to.isNull()) return;

        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

        int slide = 24;
        if (width() > 1000) slide = 32;
        else if (width() > 600) slide = 20;
        if (m_direction == StackAnimator::Direction::FadeOnly) slide = 0;

        qreal fromOffset = 0;
        qreal toOffset = 0;
        if (m_direction == StackAnimator::Direction::FromRight) {
            fromOffset = -m_progress * slide;
            toOffset = (1.0 - m_progress) * slide;
        } else if (m_direction == StackAnimator::Direction::FromLeft) {
            fromOffset = m_progress * slide;
            toOffset = -(1.0 - m_progress) * slide;
        }

        const auto drawPixmap = [&](const QPixmap &pixmap, qreal offsetX, qreal opacity) {
            if (pixmap.isNull()) return;
            painter.setOpacity(opacity);
            const int x = int(offsetX);
            if (pixmap.width() / pixmap.devicePixelRatio() == width()
                && pixmap.height() / pixmap.devicePixelRatio() == height()) {
                painter.drawPixmap(x, 0, pixmap);
            } else {
                painter.drawPixmap(QRect(x, 0, width(), height()), pixmap, pixmap.rect());
            }
        };

        drawPixmap(m_from, fromOffset, 1.0 - m_progress);
        drawPixmap(m_to, toOffset, m_progress);
    }

private:
    QPixmap m_from;
    QPixmap m_to;
    qreal m_progress = 0.0;
    StackAnimator::Direction m_direction = StackAnimator::Direction::FromRight;
};

void removeExistingOverlay(QStackedWidget *stack) {
    for (QObject *child : stack->children()) {
        if (auto *existing = dynamic_cast<FadeOverlay *>(child)) {
            existing->deleteLater();
            break;
        }
    }
}

void startOverlayAnimation(QStackedWidget *stack, const QPixmap &from, const QPixmap &to,
                           StackAnimator::Direction direction, int duration,
                           std::function<void()> onFinished = {}) {
    removeExistingOverlay(stack);

    auto *overlay = new FadeOverlay(stack, from, to);
    overlay->setDirection(direction);
    overlay->resize(stack->size());
    overlay->show();
    overlay->raise();

    auto *animation = new QVariantAnimation(overlay);
    animation->setDuration(duration);
    animation->setStartValue(0.0);
    animation->setEndValue(1.0);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(animation, &QVariantAnimation::valueChanged, overlay,
                     [overlay](const QVariant &value) { overlay->setProgress(value.toReal()); });
    QObject::connect(animation, &QVariantAnimation::finished, overlay,
                     [overlay, onFinished = std::move(onFinished)]() {
        if (onFinished) onFinished();
        overlay->deleteLater();
    });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}

} // namespace

namespace StackAnimator {

bool animate(QStackedWidget *stack, int newIndex, int duration, Direction direction) {
    if (!stack) return false;
    if (newIndex < 0 || newIndex >= stack->count()) return false;
    if (!animationsEnabled()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    const int currentIndex = stack->currentIndex();
    if (currentIndex == newIndex) return false;
    if (!stack->isVisible()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    QWidget *current = stack->widget(currentIndex);
    QWidget *next = stack->widget(newIndex);
    if (!current || !next) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    const QSize size = stack->size();
    if (size.isEmpty()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    next->resize(size);
    current->ensurePolished();
    next->ensurePolished();

    QPixmap currentPixmap = current->grab();
    QPixmap nextPixmap = next->grab();
    if (currentPixmap.isNull() && nextPixmap.isNull()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    if (currentPixmap.isNull()) {
        currentPixmap = QPixmap(size);
        currentPixmap.fill(Qt::transparent);
    }
    if (nextPixmap.isNull()) {
        nextPixmap = QPixmap(size);
        nextPixmap.fill(Qt::transparent);
    }

    QPointer<QStackedWidget> stackGuard(stack);
    startOverlayAnimation(stack, currentPixmap, nextPixmap, direction,
                          qBound(80, duration, 400),
                          [stackGuard, newIndex]() {
        if (!stackGuard) return;
        const bool signalsBlocked = stackGuard->blockSignals(true);
        stackGuard->setCurrentIndex(newIndex);
        stackGuard->blockSignals(signalsBlocked);
        if (QWidget *page = stackGuard->widget(newIndex)) page->update();
    });
    return true;
}

bool fadeIn(QStackedWidget *stack, int newIndex, int duration) {
    if (!stack) return false;
    if (newIndex < 0 || newIndex >= stack->count()) return false;
    if (!animationsEnabled()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }
    if (stack->currentIndex() == newIndex) return false;

    QWidget *next = stack->widget(newIndex);
    if (!next) return false;
    if (!stack->isVisible()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    const QSize size = stack->size();
    if (size.isEmpty()) {
        stack->setCurrentIndex(newIndex);
        return false;
    }

    next->resize(size);
    next->ensurePolished();
    stack->setCurrentIndex(newIndex);
    next->update();

    const QPixmap nextPixmap = next->grab();
    if (nextPixmap.isNull()) return false;

    startOverlayAnimation(stack, QPixmap(), nextPixmap, Direction::FadeOnly,
                          qBound(60, duration, 300));
    return true;
}

} // namespace StackAnimator
