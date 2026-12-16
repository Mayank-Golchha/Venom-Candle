#include "ReplayCsvAdapter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace vc::terminal {
namespace {

std::string trim(std::string value)
{
    const auto first = value.find_first_not_of(" \t\r\n\xef\xbb\xbf");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::vector<std::string> splitCsv(const std::string& line)
{
    std::vector<std::string> fields;
    std::string value;
    bool quoted = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char ch = line[i];
        if (ch == '"') {
            if (quoted && i + 1 < line.size() && line[i + 1] == '"') { value.push_back('"'); ++i; }
            else quoted = !quoted;
        } else if (ch == ',' && !quoted) {
            fields.push_back(trim(std::move(value)));
            value.clear();
        } else value.push_back(ch);
    }
    fields.push_back(trim(std::move(value)));
    return fields;
}

double number(const std::vector<std::string>& fields, const std::map<std::string, std::size_t>& columns,
              const char* name)
{
    const auto found = columns.find(name);
    if (found == columns.end() || found->second >= fields.size())
        throw std::runtime_error(std::string("Missing CSV column: ") + name);
    std::size_t used = 0;
    const double result = std::stod(fields[found->second], &used);
    if (used != fields[found->second].size() || !std::isfinite(result))
        throw std::runtime_error(std::string("Invalid value in CSV column: ") + name);
    return result;
}

std::pair<std::int64_t, std::int64_t> indiaDayAndTime(vc::TimestampNs timestamp)
{
    constexpr vc::TimestampNs nsPerSecond = 1'000'000'000LL;
    constexpr std::int64_t indiaOffsetSeconds = 5 * 60 * 60 + 30 * 60;
    constexpr std::int64_t secondsPerDay = 24 * 60 * 60;
    const auto localSeconds = timestamp / nsPerSecond + indiaOffsetSeconds;
    return {localSeconds / secondsPerDay, localSeconds % secondsPerDay};
}

} // namespace

ReplayCsvAdapter::~ReplayCsvAdapter() { shutdown(); }

bool ReplayCsvAdapter::open(const std::filesystem::path& file, std::string& error)
{
    try {
        std::ifstream input(file);
        if (!input) throw std::runtime_error("Could not open the selected CSV file.");
        std::string line;
        if (!std::getline(input, line)) throw std::runtime_error("The selected CSV file is empty.");
        const auto header = splitCsv(line);
        std::map<std::string, std::size_t> columns;
        for (std::size_t i = 0; i < header.size(); ++i) columns[header[i]] = i;
        for (const char* required : {"time", "ltp", "top_bid", "top_ask", "ask_vol", "bid_vol", "trade_qty", "recv_ts"})
            if (!columns.contains(required)) throw std::runtime_error(std::string("CSV is missing required column: ") + required);

        std::vector<vc::Tick> ticks;
        std::uint64_t sequence = 0;
        while (std::getline(input, line)) {
            if (trim(line).empty()) continue;
            const auto fields = splitCsv(line);
            const double recvTimestamp = number(fields, columns, "recv_ts");
            const long double nanos = static_cast<long double>(recvTimestamp) * 1'000'000'000.0L;
            if (nanos < 0.0L || nanos > static_cast<long double>(std::numeric_limits<vc::TimestampNs>::max()))
                throw std::runtime_error("Invalid recv_ts timestamp in CSV.");
            vc::Tick tick;
            tick.timestamp = static_cast<vc::TimestampNs>(nanos);
            tick.price = number(fields, columns, "ltp");
            tick.quantity = number(fields, columns, "trade_qty");
            tick.bid = number(fields, columns, "top_bid");
            tick.ask = number(fields, columns, "top_ask");
            tick.askQuantity = number(fields, columns, "ask_vol");
            tick.bidQuantity = number(fields, columns, "bid_vol");
            tick.sequence = sequence++;
            if (tick.price <= 0.0 || tick.quantity < 0.0 || tick.bidQuantity < 0.0 || tick.askQuantity < 0.0)
                throw std::runtime_error("CSV contains a non-positive LTP or negative trade/book quantity.");
            ticks.push_back(tick);
        }
        if (ticks.empty()) throw std::runtime_error("The selected CSV contains no tick rows.");
        std::stable_sort(ticks.begin(), ticks.end(), [](const auto& a, const auto& b) {
            return a.timestamp < b.timestamp;
        });
        m_instrument = {"replay:" + file.stem().string(), file.stem().string(), file.stem().string(), "FILE"};
        m_ticks = std::move(ticks);
        m_position = 0;
        m_fastForwardStartDay = -1;
        error.clear();
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

vc::brokers::BrokerCapabilities ReplayCsvAdapter::capabilities() const noexcept
{
    vc::brokers::BrokerCapabilities result;
    result.supportsLiveTicks = true;
    result.supportsHistoricalTicks = false;
    return result;
}

bool ReplayCsvAdapter::connectWithCredentials(std::string_view, std::string& error)
{
    if (m_ticks.empty()) { error = "Open a valid tick CSV file before starting Replay Mode."; return false; }
    error.clear();
    return true;
}

void ReplayCsvAdapter::requestHistory(const vc::MarketHistoryRequest& request, HistoryCallback callback)
{
    // Replay starts paused and streams rows only after Play is pressed.
    if (!callback) return;
    std::thread([generation = request.generation, callback = std::move(callback)]() mutable {
        vc::MarketHistory history;
        callback(generation, std::move(history));
    }).detach();
}

void ReplayCsvAdapter::subscribeLive(const std::string&, std::uint64_t generation, LiveCallback callback)
{
    if (!callback) return;
    {
        std::lock_guard lock(m_mutex);
        m_callbacks[generation] = std::move(callback);
        if (!m_worker.joinable()) m_worker = std::thread(&ReplayCsvAdapter::run, this);
    }
    m_changed.notify_all();
}

void ReplayCsvAdapter::unsubscribe(std::uint64_t generation) noexcept
{
    std::lock_guard lock(m_mutex);
    m_callbacks.erase(generation);
}

void ReplayCsvAdapter::disconnect() noexcept { setPlaying(false); }

void ReplayCsvAdapter::shutdown() noexcept
{
    {
        std::lock_guard lock(m_mutex);
        if (m_stop) return;
        m_stop = true;
        m_playing = false;
    }
    m_changed.notify_all();
    if (m_worker.joinable() && m_worker.get_id() != std::this_thread::get_id()) m_worker.join();
}

void ReplayCsvAdapter::setPlaying(bool playing) noexcept
{
    {
        std::lock_guard lock(m_mutex);
        m_playing = playing && !m_stop && m_position < m_ticks.size();
    }
    m_changed.notify_all();
}

bool ReplayCsvAdapter::playing() const noexcept { std::lock_guard lock(m_mutex); return m_playing; }
void ReplayCsvAdapter::setSpeed(double speed) noexcept
{
    if (!std::isfinite(speed) || speed <= 0.0) return;
    { std::lock_guard lock(m_mutex); m_speed = std::clamp(speed, 0.1, 100.0); }
    m_changed.notify_all();
}
double ReplayCsvAdapter::speed() const noexcept { std::lock_guard lock(m_mutex); return m_speed; }
std::size_t ReplayCsvAdapter::position() const noexcept { std::lock_guard lock(m_mutex); return m_position; }

void ReplayCsvAdapter::run()
{
    std::unique_lock lock(m_mutex);
    while (!m_stop) {
        m_changed.wait(lock, [this] { return m_stop || (m_playing && !m_callbacks.empty()); });
        if (m_stop) break;
        if (m_position >= m_ticks.size()) { m_playing = false; continue; }
        if (m_position > 0) {
            const auto previousTimestamp = m_ticks[m_position - 1].timestamp;
            const auto nextTimestamp = m_ticks[m_position].timestamp;
            constexpr std::int64_t fastForwardStart = 15 * 60 * 60 + 29 * 60;
            constexpr std::int64_t nextSessionOpen = 9 * 60 * 60 + 15 * 60;
            const auto [previousDay, previousTime] = indiaDayAndTime(previousTimestamp);
            const auto [nextDay, nextTime] = indiaDayAndTime(nextTimestamp);
            if (m_fastForwardStartDay < 0 && previousTime >= fastForwardStart)
                m_fastForwardStartDay = previousDay;

            vc::TimestampNs delta = std::max<vc::TimestampNs>(0, nextTimestamp - previousTimestamp);
            if (m_fastForwardStartDay >= 0) {
                // Stream every remaining tick without delay until the first
                // tick at/after 09:15 IST on a later date, including weekends.
                delta = 0;
                if (nextDay > m_fastForwardStartDay && nextTime >= nextSessionOpen)
                    m_fastForwardStartDay = -1;
            }
            const auto wait = std::chrono::duration<double>(static_cast<double>(delta) / 1e9 / m_speed);
            if (m_changed.wait_for(lock, wait, [this] { return m_stop || !m_playing || m_callbacks.empty(); })) continue;
        }
        const vc::Tick tick = m_ticks[m_position++];
        std::vector<std::pair<std::uint64_t, LiveCallback>> callbacks;
        callbacks.reserve(m_callbacks.size());
        for (const auto& entry : m_callbacks) callbacks.push_back(entry);
        if (m_position >= m_ticks.size()) m_playing = false;
        lock.unlock();
        for (const auto& [generation, callback] : callbacks) callback(generation, tick);
        lock.lock();
    }
}

} // namespace vc::terminal
