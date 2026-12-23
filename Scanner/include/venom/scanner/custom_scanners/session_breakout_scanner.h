#pragma once

#include "venom/scanner/types.h"

#include <algorithm>
#include <optional>

namespace vc::scanner::custom_scanners {

struct SessionWindow {
    TimestampNs open = 0;
    TimestampNs close = 0;
};

// NSE regular equity session, expressed in UTC nanoseconds.
[[nodiscard]] inline std::optional<SessionWindow> nseSession(TimestampNs timestamp)
{
    constexpr TimestampNs minute = 60'000'000'000LL;
    constexpr TimestampNs day = 1440 * minute;
    constexpr TimestampNs ist = 330 * minute;
    if (timestamp <= 0) return std::nullopt;
    const TimestampNs midnight = ((timestamp + ist) / day) * day - ist;
    SessionWindow session{midnight + (9 * 60 + 15) * minute,
                          midnight + (15 * 60 + 30) * minute};
    if (timestamp < session.open || timestamp >= session.close) return std::nullopt;
    return session;
}

enum class BreakoutDirection { High, Low };

struct SessionBreakout {
    BreakoutDirection direction;
    double level = 0;
    TimestampNs timestamp = 0;
};

// One tracker per instrument. Seed from today's intraday history before
// reporting. Ticks received during the history request are included in the seed.
class SessionBreakoutScanner {
public:
    void seed(SessionWindow session, double high, double low,
              double activeHighLevel = 0, double activeLowLevel = 0)
    {
        if (session.open < m_sessionOpen) return;
        selectSession(session);
        if (!finite(high) || !finite(low) || low <= 0 || high < low) return;
        if (activeHighLevel <= 0 && m_high > high) activeHighLevel = high;
        if (activeLowLevel <= 0 && m_low < low) activeLowLevel = low;
        m_high = std::max(m_high, high);
        m_low = std::min(m_low, low);
        if (finite(activeHighLevel) && activeHighLevel > 0) {
            m_highLocked = true;
            m_highLevel = activeHighLevel;
        }
        if (finite(activeLowLevel) && activeLowLevel > 0) {
            m_lowLocked = true;
            m_lowLevel = activeLowLevel;
        }
        m_ready = true;
    }

    void observe(SessionWindow session, TimestampNs timestamp, double price, double maxMovePct)
    {
        if (timestamp < session.open || timestamp >= session.close || !finite(price) || price <= 0) return;
        if (m_sessionOpen > session.open) return;
        selectSession(session);
        if (timestamp < m_lastTimestamp) return;
        m_lastTimestamp = timestamp;
        if (!m_ready) {
            m_high = std::max(m_high, price);
            m_low = std::min(m_low, price);
            return;
        }

        if (m_highLocked && price <= m_highLevel) m_highLocked = false;
        if (m_lowLocked && price >= m_lowLevel) m_lowLocked = false;
        if (m_signal) {
            const double distance = m_signal->direction == BreakoutDirection::High
                ? (price / m_signal->level - 1) * 100
                : (1 - price / m_signal->level) * 100;
            if (distance <= 0 || distance > maxMovePct) m_signal.reset();
        }
        if (price > m_high) {
            if (!m_highLocked) {
                m_highLevel = m_high;
                m_highLocked = true;
                if ((price / m_highLevel - 1) * 100 <= maxMovePct)
                    m_signal = SessionBreakout{BreakoutDirection::High, m_highLevel, timestamp};
            }
            m_high = price;
        }
        if (price < m_low) {
            if (!m_lowLocked) {
                m_lowLevel = m_low;
                m_lowLocked = true;
                if ((1 - price / m_lowLevel) * 100 <= maxMovePct)
                    m_signal = SessionBreakout{BreakoutDirection::Low, m_lowLevel, timestamp};
            }
            m_low = price;
        }
    }

    [[nodiscard]] std::optional<SessionBreakout> signal(TimestampNs now, DurationNs maxAge) const
    {
        if (!m_signal || now < m_signal->timestamp || now - m_signal->timestamp > maxAge) return std::nullopt;
        return m_signal;
    }

private:
    void selectSession(SessionWindow session)
    {
        if (session.open <= m_sessionOpen) return;
        *this = SessionBreakoutScanner{};
        m_sessionOpen = session.open;
    }

    TimestampNs m_sessionOpen = 0;
    TimestampNs m_lastTimestamp = 0;
    double m_high = 0;
    double m_low = kInf;
    double m_highLevel = 0;
    double m_lowLevel = 0;
    bool m_ready = false;
    bool m_highLocked = false;
    bool m_lowLocked = false;
    std::optional<SessionBreakout> m_signal;
};

} // namespace vc::scanner::custom_scanners
