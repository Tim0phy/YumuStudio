#pragma once

#include <QObject>
#include <QTimer>
#include <QElapsedTimer>
#include <QColor>
#include <functional>
#include <limits>

// Spring dynamics in the spirit of Apple's "Designing Fluid Interfaces":
// a critically damped (or slightly under-damped) spring parameterized by
// RESPONSE (how fast the value reaches its target, in seconds) and DAMPING
// RATIO (1 = critically damped / no overshoot, <1 overshoots).
//
// Unlike a fixed-duration easing curve, the spring is interruptible: a new
// target can be assigned mid-flight and the animation continues from the
// current value *and velocity*, so motion never jumps.
//
// Usage:
//   Spring::animate(target, from, to, onValue, Spring::Preset::Default);
// or drive it manually with setTarget().
namespace Spring {

struct Parameters {
    double response = 0.35;      // seconds; lower = snappier
    double dampingRatio = 1.0;   // 1.0 = critically damped, 0.8 = gentle overshoot
};

// House presets, tuned for a desktop utility (all perceivable but calm).
namespace Preset {
// Standard right-out transitions: sidebar pages, fades, slides.
inline constexpr Parameters Default { 0.36, 1.0 };
// Quick utility feedback: hover accents, toggles, small fades.
inline constexpr Parameters Snappy  { 0.28, 1.0 };
// Roomier entrance for overlays/popovers — barely perceptible settle.
inline constexpr Parameters Gentle  { 0.45, 1.0 };
// Momentum interactions (e.g. flick): slight, deliberate overshoot.
inline constexpr Parameters Momentum{ 0.40, 0.82 };
} // namespace Preset

// A single spring channel (one scalar). Parent-owned lifetime.
class SpringChannel : public QObject {
    Q_OBJECT
public:
    explicit SpringChannel(QObject *parent = nullptr);

    // Start (or retarget) the spring. `from` and `initialVelocity` are used
    // only on the first start; afterwards the current value/velocity are kept.
    void configure(qreal from, qreal to, double response, double dampingRatio,
                   qreal initialVelocity = 0.0);
    void setTarget(qreal to, qreal velocityHint = std::numeric_limits<qreal>::max());

    qreal value() const { return m_x; }
    qreal velocity() const { return m_v; }
    bool isSettled() const { return m_settled; }

    std::function<void(qreal)> onUpdate;   // every integration step
    std::function<void(qreal)> onFinished; // fires once when settled

    void stop();

private Q_SLOTS:
    void tick();

private:
    void integrate(double dt);

    double m_response = 0.36;
    double m_zeta = 1.0;
    qreal m_x = 0.0, m_v = 0.0, m_target = 0.0;
    qreal m_epsilon = 0.01;
    bool m_settled = true;
    QTimer *m_timer = nullptr;
    QElapsedTimer m_clock;
    qint64 m_lastNs = 0;
};

// One-shot helper: animate from → to with a preset, calling onValue on each
// step. Returns the channel so callers can retarget it; the channel deletes
// itself when it settles unless keepAlive is requested.
SpringChannel *animate(QObject *scope, qreal from, qreal to,
                       const std::function<void(qreal)> &onValue,
                       const std::function<void()> &onDone,
                       const Parameters &preset = Preset::Default,
                       qreal initialVelocity = 0.0,
                       bool keepAlive = false);

} // namespace Spring
