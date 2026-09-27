#pragma once

class QStackedWidget;

namespace StackAnimator {

enum class Direction {
    FromRight,
    FromLeft,
    FadeOnly
};

// Animated transition. Returns true if animation started, false if fell back
// to instant switch (e.g. pixmap capture failed, same index, or stack hidden).
bool animate(QStackedWidget *stack, int newIndex, int duration = 160,
             Direction dir = Direction::FromRight);

// Instant switch + quick fade-in of the new page (single pixmap grab).
// Preferred for heavy pages (e.g. Settings): first paint is immediate, the
// 140ms fade only masks the pop. Falls back to instant on failure.
bool fadeIn(QStackedWidget *stack, int newIndex, int duration = 140);

} // namespace StackAnimator
