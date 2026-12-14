#pragma once

class QStackedWidget;

namespace StackAnimator {

enum class Direction {
    FromRight,
    FromLeft,
    FadeOnly
};

// Animated cross-dissolve to `newIndex` driven by a critically damped spring.
// Returns true if a transition was started, false if it fell back to an
// instant switch (reduced motion, hidden stack, same index).
bool animate(QStackedWidget *stack, int newIndex, int duration = 0,
             Direction dir = Direction::FromRight);

// Same transition; kept for call-site clarity for content swaps.
bool fadeIn(QStackedWidget *stack, int newIndex, int duration = 0);

// Returns true when system UI animations are enabled (respects Windows
// SPI_GETCLIENTAREAANIMATION and macOS Reduce Motion).
bool animationsEnabled();

} // namespace StackAnimator
