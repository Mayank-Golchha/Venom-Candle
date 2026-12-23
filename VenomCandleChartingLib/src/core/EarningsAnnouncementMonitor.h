#pragma once

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "charts/ChartEventTag.h"

namespace vc {

struct CompletedEarningsLookup {
    std::string symbol;
    std::vector<ChartEventTag> events;
};

class EarningsAnnouncementMonitor {
public:
    EarningsAnnouncementMonitor();
    ~EarningsAnnouncementMonitor();
    EarningsAnnouncementMonitor(const EarningsAnnouncementMonitor&) = delete;
    EarningsAnnouncementMonitor& operator=(const EarningsAnnouncementMonitor&) = delete;
    void request(std::string symbol);
    std::vector<CompletedEarningsLookup> takeCompleted();

private:
    void worker();
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stopping = false;
    std::string m_pendingSymbol;
    std::unordered_map<std::string, std::string> m_requestedToday;
    std::vector<CompletedEarningsLookup> m_completed;
    std::thread m_thread;
};

} // namespace vc
