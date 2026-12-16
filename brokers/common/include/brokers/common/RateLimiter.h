// Small reusable, thread-safe request pacer.
#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>

namespace vc::brokers::common {

class RateLimiter {
public:
    using CancelPredicate = std::function<bool()>;

    explicit RateLimiter(std::chrono::milliseconds interval = {})
        : m_interval(std::max<std::chrono::milliseconds>(interval, std::chrono::milliseconds(0))) {}

    void setInterval(std::chrono::milliseconds interval) {
        std::lock_guard lock(m_mutex);
        m_interval = std::max<std::chrono::milliseconds>(interval, std::chrono::milliseconds(0));
    }

    [[nodiscard]] std::chrono::milliseconds interval() const {
        std::lock_guard lock(m_mutex);
        return m_interval;
    }

    // Blocks until the next slot is available. Returns false when the caller
    // cancels or when the client is shutting down.
    bool acquire(const CancelPredicate& cancelled = {}) {
        const auto poll = std::chrono::milliseconds(50);
        std::unique_lock lock(m_mutex);
        for (;;) {
            if (cancelled) {
                bool stop = false;
                try { stop = cancelled(); } catch (...) { stop = true; }
                if (stop) return false;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= m_nextAllowed) break;
            const auto remaining = m_nextAllowed - now;
            m_cv.wait_for(lock, std::min<std::chrono::steady_clock::duration>(remaining, poll));
        }
        m_nextAllowed = std::chrono::steady_clock::now() + m_interval;
        return true;
    }

    // Push the next allowed slot further into the future (provider cooldown).
    void deferFor(std::chrono::milliseconds delay) {
        std::lock_guard lock(m_mutex);
        const auto target = std::chrono::steady_clock::now() + std::max<std::chrono::milliseconds>(delay, std::chrono::milliseconds(0));
        if (target > m_nextAllowed) m_nextAllowed = target;
        m_cv.notify_all();
    }

    void reset() {
        std::lock_guard lock(m_mutex);
        m_nextAllowed = {};
        m_cv.notify_all();
    }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::chrono::milliseconds m_interval{};
    std::chrono::steady_clock::time_point m_nextAllowed{};
};

} // namespace vc::brokers::common
