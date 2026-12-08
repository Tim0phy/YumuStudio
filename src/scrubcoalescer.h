#pragma once
#include <QtGlobal>
#include <optional>

// Frame-paced seek coalescer for smooth timeline scrubbing.
//
// Limits decoder seeks to at most one in-flight seek at a time (paced by
// incoming video frames with a watchdog fallback) and a minimum interval
// between dispatches, while always preserving the newest target so release
// settles on the exact final timestamp.
class ScrubCoalescer {
public:
    static constexpr qint64 kMinIntervalMs = 50;
    static constexpr qint64 kInFlightWatchdogMs = 140;

    void begin() {
        m_active = true;
        m_inFlight = false;
        m_queuedPosMs = -1;
    }

    std::optional<qint64> request(qint64 posMs, qint64 nowMs) {
        m_queuedPosMs = posMs;
        if (!m_inFlight && (m_lastDispatchAtMs < 0 || nowMs - m_lastDispatchAtMs >= kMinIntervalMs)) {
            if (posMs == m_lastDispatchedMs) {
                m_queuedPosMs = -1;
                return std::nullopt;
            }
            m_inFlight = true;
            m_lastDispatchedMs = posMs;
            m_lastDispatchAtMs = nowMs;
            m_queuedPosMs = -1;
            return posMs;
        }
        return std::nullopt;
    }

    std::optional<qint64> onFrameArrived(qint64 nowMs) {
        if (!m_inFlight) return std::nullopt;
        m_inFlight = false;
        if (m_queuedPosMs >= 0 && m_queuedPosMs != m_lastDispatchedMs
            && (m_lastDispatchAtMs < 0 || nowMs - m_lastDispatchAtMs >= kMinIntervalMs)) {
            const qint64 target = m_queuedPosMs;
            m_inFlight = true;
            m_lastDispatchedMs = target;
            m_lastDispatchAtMs = nowMs;
            m_queuedPosMs = -1;
            return target;
        }
        return std::nullopt;
    }

    std::optional<qint64> onTimerTick(qint64 nowMs) {
        if (m_inFlight && m_lastDispatchAtMs >= 0 && (nowMs - m_lastDispatchAtMs >= kInFlightWatchdogMs)) {
            m_inFlight = false;
        }
        if (!m_inFlight && m_queuedPosMs >= 0 && m_queuedPosMs != m_lastDispatchedMs
            && (m_lastDispatchAtMs < 0 || nowMs - m_lastDispatchAtMs >= kMinIntervalMs)) {
            const qint64 target = m_queuedPosMs;
            m_inFlight = true;
            m_lastDispatchedMs = target;
            m_lastDispatchAtMs = nowMs;
            m_queuedPosMs = -1;
            return target;
        }
        return std::nullopt;
    }

    qint64 nextDelayMs(qint64 nowMs) const {
        if (!m_active) return -1;
        if (m_inFlight) {
            return qMax<qint64>(1, kInFlightWatchdogMs - (nowMs - m_lastDispatchAtMs));
        }
        if (m_queuedPosMs >= 0 && m_queuedPosMs != m_lastDispatchedMs) {
            return qMax<qint64>(1, kMinIntervalMs - (nowMs - m_lastDispatchAtMs));
        }
        return -1;
    }

    std::optional<qint64> end(qint64 finalPosMs) {
        const bool needFinal = m_inFlight || (finalPosMs != m_lastDispatchedMs);
        m_active = false;
        m_inFlight = false;
        m_queuedPosMs = -1;
        m_lastDispatchedMs = finalPosMs;
        return needFinal ? std::optional<qint64>(finalPosMs) : std::nullopt;
    }

    void reset(qint64 directPosMs = -1) {
        m_active = false;
        m_inFlight = false;
        m_queuedPosMs = -1;
        m_lastDispatchedMs = directPosMs;
        m_lastDispatchAtMs = -1;
    }

    bool isActive() const { return m_active; }
    bool isInFlight() const { return m_inFlight; }

private:
    bool m_active = false;
    bool m_inFlight = false;
    qint64 m_queuedPosMs = -1;
    qint64 m_lastDispatchedMs = -1;
    qint64 m_lastDispatchAtMs = -1;
};
