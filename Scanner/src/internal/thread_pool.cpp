#include "internal/thread_pool.h"

#include <algorithm>

namespace vc::scanner::detail {

ThreadPool::ThreadPool(std::size_t threadCount)
{
    if (threadCount == 0) {
        threadCount = std::thread::hardware_concurrency();
        if (threadCount == 0) threadCount = 1;
    }
    // One caller thread also participates, so keep the pool modest.
    threadCount = std::max<std::size_t>(1, threadCount);
    m_threads.reserve(threadCount);
    for (std::size_t i = 0; i < threadCount; ++i) {
        m_threads.emplace_back([this] { workerLoop(); });
    }
}

ThreadPool::~ThreadPool()
{
    {
        std::lock_guard lock(m_jobMutex);
        m_stop = true;
        ++m_generation;
    }
    m_jobCv.notify_all();
    for (auto& thread : m_threads) {
        if (thread.joinable()) thread.join();
    }
}

void ThreadPool::workerLoop()
{
    std::size_t seen = 0;
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock lock(m_jobMutex);
            m_jobCv.wait(lock, [this, &seen] { return m_stop || m_generation != seen; });
            if (m_stop) return;
            seen = m_generation;
            job = m_job;
        }
        if (job) job();
        {
            std::lock_guard lock(m_jobMutex);
            if (m_pending > 0) --m_pending;
            if (m_pending == 0) m_doneCv.notify_all();
        }
    }
}

} // namespace vc::scanner::detail
