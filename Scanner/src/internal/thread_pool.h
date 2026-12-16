#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace vc::scanner::detail {

class ThreadPool {
public:
    explicit ThreadPool(std::size_t threadCount = 0);
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    [[nodiscard]] std::size_t size() const noexcept { return m_threads.size(); }

    // Executes fn(i) for i in [begin, end). The call blocks until all work is
    // complete and rethrows the first exception. fn must be thread-safe for
    // distinct indices.
    template <typename Fn>
    void parallelFor(std::size_t begin, std::size_t end, std::size_t grain, Fn&& fn)
    {
        if (begin >= end) return;
        if (m_threads.empty() || (end - begin) <= grain) {
            for (std::size_t i = begin; i < end; ++i) fn(i);
            return;
        }

        std::unique_lock lock(m_jobMutex);
        m_exception = nullptr;
        m_job = [this, begin, end, grain, &fn] {
            for (;;) {
                std::size_t start = m_next.fetch_add(grain, std::memory_order_relaxed);
                if (start >= end) break;
                std::size_t stop = start + grain;
                if (stop > end) stop = end;
                try {
                    for (std::size_t i = start; i < stop; ++i) fn(i);
                } catch (...) {
                    std::lock_guard guard(m_exceptionMutex);
                    if (!m_exception) m_exception = std::current_exception();
                    m_next.store(end, std::memory_order_relaxed);
                    break;
                }
            }
        };
        m_next.store(begin, std::memory_order_relaxed);
        m_pending = m_threads.size();
        ++m_generation;
        m_jobCv.notify_all();
        m_doneCv.wait(lock, [this] { return m_pending == 0; });
        m_job = {};
        if (m_exception) std::rethrow_exception(m_exception);
    }

private:
    void workerLoop();

    std::vector<std::thread> m_threads;
    std::mutex m_jobMutex;
    std::condition_variable m_jobCv;
    std::condition_variable m_doneCv;
    std::function<void()> m_job;
    std::atomic<std::size_t> m_next{0};
    std::size_t m_generation = 0;
    std::size_t m_pending = 0;
    bool m_stop = false;

    std::mutex m_exceptionMutex;
    std::exception_ptr m_exception;
};

} // namespace vc::scanner::detail
