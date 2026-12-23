#include "core/EarningsAnnouncementMonitor.h"

#include "stockdata/StockDataEngine.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <exception>
#include <iostream>
#include <set>

namespace vc {
namespace {
std::string nseSymbol(std::string symbol)
{
    std::transform(symbol.begin(), symbol.end(), symbol.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const auto colon = symbol.rfind(':');
    if (colon != std::string::npos) symbol.erase(0, colon + 1);
    constexpr const char* suffix = "-EQ";
    if (symbol.size() > 3 && symbol.compare(symbol.size() - 3, 3, suffix) == 0) symbol.resize(symbol.size() - 3);
    return symbol;
}

std::string dateOnly(std::string value)
{
    if (value.size() >= 10 && value[4] == '-' && value[7] == '-') return value.substr(0, 10);
    // NSE sometimes returns DD-MM-YYYY or DD/MM/YYYY.
    if (value.size() >= 10 && value[2] == value[5] && (value[2] == '-' || value[2] == '/') &&
        std::isdigit(static_cast<unsigned char>(value[6])))
        return value.substr(6, 4) + "-" + value.substr(3, 2) + "-" + value.substr(0, 2);
    // Other NSE routes use DD-MMM-YYYY, optionally followed by a time.
    if (value.size() >= 11 && value[2] == '-') {
        static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        for (int i = 0; i < 12; ++i) {
            if (value.compare(3, 3, months[i]) == 0)
                return value.substr(7, 4) + "-" + (i < 9 ? "0" : "") + std::to_string(i + 1) + "-" + value.substr(0, 2);
        }
    }
    return {};
}

std::string todayUtc()
{
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &now);
#else
    gmtime_r(&now, &tm);
#endif
    char date[16]{};
    std::strftime(date, sizeof(date), "%Y-%m-%d", &tm);
    return date;
}
}

EarningsAnnouncementMonitor::EarningsAnnouncementMonitor() : m_thread(&EarningsAnnouncementMonitor::worker, this) {}
EarningsAnnouncementMonitor::~EarningsAnnouncementMonitor()
{
    { std::lock_guard<std::mutex> lock(m_mutex); m_stopping = true; }
    m_wake.notify_one();
    if (m_thread.joinable()) m_thread.join();
}
void EarningsAnnouncementMonitor::request(std::string symbol)
{
    if (symbol.empty()) return;
    symbol = nseSymbol(std::move(symbol));
    if (symbol.empty()) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    const std::string day = todayUtc();
    const auto found = m_requestedToday.find(symbol);
    if (found != m_requestedToday.end() && found->second == day) return;
    m_requestedToday[symbol] = day;
    m_pendingSymbol = std::move(symbol);
    m_wake.notify_one();
}

std::vector<CompletedEarningsLookup> EarningsAnnouncementMonitor::takeCompleted()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<CompletedEarningsLookup> result;
    result.swap(m_completed);
    return result;
}

void EarningsAnnouncementMonitor::worker()
{
    for (;;) {
        std::string symbol;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait(lock, [this] { return m_stopping || !m_pendingSymbol.empty(); });
            if (m_stopping) return;
            symbol = std::move(m_pendingSymbol);
            m_pendingSymbol.clear();
        }
        try {
            stockdata::StockDataEngine engine;
            const auto data = engine.fetchFinancials(symbol, 0);
            const std::string cutoff = [] { const auto now = std::chrono::system_clock::now(); const auto then = now - std::chrono::hours(24 * 365 * 20); const std::time_t t = std::chrono::system_clock::to_time_t(then); std::tm tm{};
#ifdef _WIN32
                gmtime_s(&tm, &t);
#else
                gmtime_r(&t, &tm);
#endif
                char out[16]{}; std::strftime(out, sizeof(out), "%Y-%m-%d", &tm); return std::string(out); }();
            std::set<std::string> dates;
            std::set<std::pair<std::string, int>> datedQuarters;
            for (const auto& filing : data.filings) {
                if (!filing.canonicalForPeriod || filing.periodEnd < cutoff) continue;
                const std::string broadcast = dateOnly(filing.broadcastAt);
                const std::string filed = dateOnly(filing.filedAt);
                const std::string date = broadcast.empty() ? filed : broadcast;
                if (!date.empty()) {
                    dates.insert(date);
                    if (filing.periodEnd.size() >= 7) {
                        const int month = std::stoi(filing.periodEnd.substr(5, 2));
                        const int quarter = month == 6 ? 1 : month == 9 ? 2 : month == 12 ? 3 : month == 3 ? 4 : 0;
                        if (quarter != 0 && (filing.resultType != "Annual")) datedQuarters.emplace(date, quarter);
                    }
                }
            }
            std::cout << "\n[Quarterly result announcement dates] " << symbol << " (last 20 years)\n";
            for (const auto& date : dates) std::cout << "  " << date << '\n';
            if (dates.empty()) {
                std::cout << "  No dates returned. Integrated: " << stockdata::toString(data.integratedMeta.status)
                          << " (" << data.integratedMeta.recordCount << "), legacy: "
                          << stockdata::toString(data.legacyMeta.status) << " (" << data.legacyMeta.recordCount << ").\n";
                if (!data.integratedMeta.error.empty()) std::cout << "  Integrated error: " << data.integratedMeta.error << '\n';
                if (!data.legacyMeta.error.empty()) std::cout << "  Legacy error: " << data.legacyMeta.error << '\n';
                if (!data.integratedMeta.notes.empty()) std::cout << "  Integrated notes: " << data.integratedMeta.notes << '\n';
                if (!data.legacyMeta.notes.empty()) std::cout << "  Legacy notes: " << data.legacyMeta.notes << '\n';
            }
            std::cout.flush();
            CompletedEarningsLookup completed;
            completed.symbol = symbol;
            for (const auto& [date, quarter] : datedQuarters) {
                completed.events.push_back({date, "R",
                    "Quarterly Q" + std::to_string(quarter) + " result announced",
                    "Announcement date: " + date});
            }
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_completed.push_back(std::move(completed));
            }
        } catch (const std::exception& e) { std::cerr << "[Quarterly result dates] " << symbol << ": " << e.what() << '\n'; }
    }
}
} // namespace vc
