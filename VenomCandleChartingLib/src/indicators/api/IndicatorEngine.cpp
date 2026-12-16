#include "indicators/api/IndicatorEngine.h"

#include <algorithm>
#include <exception>
#include <new>

#include "utils/Log.h"

namespace vc {

IndicatorEngine::IndicatorEngine(unsigned threadCount)
{
    m_workers.reserve(threadCount);
    for (unsigned i = 0; i < threadCount; ++i) {
        m_workers.emplace_back([this] { workerLoop(); });
    }
}

IndicatorEngine::~IndicatorEngine()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
    }
    m_workCv.notify_all();
    for (auto& t : m_workers) {
        t.join();
    }
}

void IndicatorEngine::submit(std::function<void()> fn)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_queue.push(std::move(fn));
        ++m_pending;
    }
    m_workCv.notify_one();
}

void IndicatorEngine::flush()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    m_doneCv.wait(lock, [this] { return m_pending == 0; });
}

void IndicatorEngine::workerLoop()
{
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_workCv.wait(lock, [this] { return m_stop || !m_queue.empty(); });
            if (m_stop && m_queue.empty()) {
                return;
            }
            task = std::move(m_queue.front());
            m_queue.pop();
        }

        try {
            task();
        } catch (const std::bad_alloc&) {
            log::error("Indicator worker ran out of memory; skipped one indicator update");
        } catch (const std::exception& error) {
            log::error("Indicator worker failed: %s", error.what());
        } catch (...) {
            log::error("Indicator worker failed with an unknown exception");
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            --m_pending;
        }
        m_doneCv.notify_all();
    }
}

} // namespace vc
