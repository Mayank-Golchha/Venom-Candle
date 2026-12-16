#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace vc {

// A simple fixed-size thread pool for indicator computation tasks.
// Workers call submit(); the render thread calls flush() before reading results.
class IndicatorEngine {
public:
    explicit IndicatorEngine(unsigned threadCount =
        std::max(1u, std::min(2u, std::thread::hardware_concurrency() / 2)));
    ~IndicatorEngine();

    IndicatorEngine(const IndicatorEngine&) = delete;
    IndicatorEngine& operator=(const IndicatorEngine&) = delete;

    // Post a task to the pool. Safe to call from any thread.
    void submit(std::function<void()> fn);

    // Block until all submitted tasks have completed. Call from the render
    // thread before reading committed indicator data.
    void flush();

private:
    void workerLoop();

    std::vector<std::thread>           m_workers;
    std::queue<std::function<void()>>  m_queue;
    std::mutex                         m_mutex;
    std::condition_variable            m_workCv;
    std::condition_variable            m_doneCv;
    int                                m_pending = 0;
    bool                               m_stop    = false;
};

} // namespace vc
