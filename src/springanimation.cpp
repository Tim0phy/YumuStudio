#include "springanimation.h"

#include <QElapsedTimer>
#include <QTimer>
#include <QtMath>
#include <algorithm>

namespace Spring {

SpringChannel::SpringChannel(QObject *parent) : QObject(parent) {
    m_timer = new QTimer(this);
    m_timer->setTimerType(Qt::PreciseTimer);
    m_timer->setInterval(8); // ~120 Hz
    connect(m_timer, &QTimer::timeout, this, &SpringChannel::tick);
    m_clock.start();
}

void SpringChannel::configure(qreal from, qreal to, double response,
                              double dampingRatio, qreal initialVelocity) {
    m_response = std::max(0.08, response);
    m_zeta = std::clamp(dampingRatio, 0.05, 4.0);
    m_x = from;
    m_target = to;
    m_v = initialVelocity;
    // Settle epsilon scales with the travelled distance so small fades (0..1)
    // and large slides (600px) both terminate at a sensible point.
    m_epsilon = std::max<qreal>(0.0008, qFabs(to - from) * 0.0008);
    m_settled = qFabs(m_x - m_target) <= m_epsilon && qFabs(m_v) < 0.01;
    if (m_settled) {
        if (onUpdate) onUpdate(m_x);
        if (onFinished) onFinished(m_x);
        return;
    }
    m_lastNs = m_clock.nsecsElapsed();
    if (!m_timer->isActive()) m_timer->start();
}

void SpringChannel::setTarget(qreal to, qreal velocityHint) {
    m_target = to;
    if (velocityHint != std::numeric_limits<qreal>::max())
        m_v = velocityHint;
    m_settled = false;
    m_epsilon = std::max<qreal>(0.0008, qFabs(to - m_x) * 0.0008);
    m_lastNs = m_clock.nsecsElapsed();
    if (!m_timer->isActive()) m_timer->start();
}

void SpringChannel::stop() {
    m_timer->stop();
    m_settled = true;
}

void SpringChannel::tick() {
    const qint64 nowNs = m_clock.nsecsElapsed();
    double dt = double(nowNs - m_lastNs) / 1e9;
    m_lastNs = nowNs;
    dt = std::clamp(dt, 0.0, 1.0 / 30.0); // clamp hitches; never explode
    if (dt <= 0.0) return;

    const int steps = std::max(1, int(std::ceil(dt / (1.0 / 240.0))));
    const double h = dt / steps;
    for (int i = 0; i < steps; ++i) integrate(h);

    if (qFabs(m_x - m_target) <= m_epsilon && qFabs(m_v) < 0.005) {
        m_x = m_target;
        m_v = 0;
        m_settled = true;
        m_timer->stop();
        if (onUpdate) onUpdate(m_x);
        if (onFinished) onFinished(m_x);
    } else if (onUpdate) {
        onUpdate(m_x);
    }
}

void SpringChannel::integrate(double dt) {
    // Stiffness k = (2*pi / response)^2 ; damping c = 2 * zeta * omega
    constexpr double kPi = 3.14159265358979323846;
    const double omega = 2.0 * kPi / m_response;
    const double k = omega * omega;
    const double c = 2.0 * m_zeta * omega;
    const double F = -k * double(m_x - m_target) - c * double(m_v);
    m_v = m_v + qreal(F * dt);
    m_x = m_x + qreal(m_v * dt);
}

SpringChannel *animate(QObject *scope, qreal from, qreal to,
                       const std::function<void(qreal)> &onValue,
                       const std::function<void()> &onDone,
                       const Parameters &preset,
                       qreal initialVelocity,
                       bool keepAlive) {
    auto *ch = new SpringChannel(scope ? scope : nullptr);
    ch->onUpdate = onValue;
    ch->onFinished = [onDone, ch, keepAlive](qreal) {
        if (onDone) onDone();
        if (!keepAlive) ch->deleteLater();
    };
    ch->configure(from, to, preset.response, preset.dampingRatio, initialVelocity);
    return ch;
}

} // namespace Spring
