#pragma once

#include "brokers/BrokerAdapter.h"

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

namespace vc::terminal {

// File-backed source used only by the terminal's Replay Mode login choice.
class ReplayCsvAdapter final : public vc::brokers::BrokerAdapter {
public:
    ~ReplayCsvAdapter() override;
    bool open(const std::filesystem::path& file, std::string& error);

    [[nodiscard]] std::string_view brokerId() const noexcept override { return "replay"; }
    [[nodiscard]] std::string_view displayName() const noexcept override { return "Replay Mode"; }
    [[nodiscard]] std::string_view logoPath() const noexcept override { return {}; }
    [[nodiscard]] vc::brokers::BrokerCapabilities capabilities() const noexcept override;
    [[nodiscard]] vc::Instrument defaultChartInstrument() const override { return m_instrument; }
    std::vector<vc::Instrument> chartInstruments() override { return {m_instrument}; }
    bool connectWithCredentials(std::string_view, std::string& error) override;
    void requestHistory(const vc::MarketHistoryRequest&, HistoryCallback callback) override;
    void subscribeLive(const std::string&, std::uint64_t generation, LiveCallback callback) override;
    void unsubscribe(std::uint64_t generation) noexcept override;
    void disconnect() noexcept override;
    void shutdown() noexcept override;

    void setPlaying(bool playing) noexcept;
    [[nodiscard]] bool playing() const noexcept;
    void setSpeed(double speed) noexcept;
    [[nodiscard]] double speed() const noexcept;
    [[nodiscard]] std::size_t position() const noexcept;
    [[nodiscard]] std::size_t tickCount() const noexcept { return m_ticks.size(); }

private:
    void run();

    vc::Instrument m_instrument;
    std::vector<vc::Tick> m_ticks;
    mutable std::mutex m_mutex;
    std::condition_variable m_changed;
    std::map<std::uint64_t, LiveCallback> m_callbacks;
    std::thread m_worker;
    std::size_t m_position = 0;
    double m_speed = 1.0;
    std::int64_t m_fastForwardStartDay = -1;
    bool m_playing = false;
    bool m_stop = false;
};

} // namespace vc::terminal
