#pragma once

#include "brokers/BrokerManager.h"

#include <mutex>
#include <chrono>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>

namespace vc { class Chart; }

namespace vc::terminal {

class OptionChainConnector {
public:
    explicit OptionChainConnector(brokers::BrokerAdapter& adapter) : m_adapter(adapter) {}
    ~OptionChainConnector();

    void start(vc::Chart& chart, brokers::BrokerManager::Connection& connection,
               const std::vector<vc::Instrument>& underlyings);
    void stop() noexcept;

private:
    void onOptionInstruments(std::vector<brokers::OptionInstrument> instruments);
    void onOptionChainDemandChanged(bool needed, const vc::Instrument& activeInstrument);
    void requestOptionCatalog();
    void requestGreeksForActive(const vc::Instrument& activeInstrument);
    void requestPremiumHistory(const vc::OptionContractKey& contract);
    void updateSpot(const std::string& underlyingKey, const vc::Tick& tick);
    void refreshOptionSubscriptions();
    std::vector<brokers::OptionInstrument> nearestExpiryContracts(
        std::vector<brokers::OptionInstrument> instruments) const;

    brokers::BrokerAdapter& m_adapter;
    brokers::BrokerManager::Connection* m_connection = nullptr;
    vc::Chart* m_chart = nullptr;
    std::mutex m_mutex;
    bool m_stopping = false;
    bool m_demandEnabled = false;
    bool m_catalogRequested = false;
    std::string m_activeRoot;
    vc::Instrument m_demandInstrument;
    std::vector<std::uint64_t> m_generations;
    std::vector<std::uint64_t> m_spotGenerations;
    std::vector<std::uint64_t> m_optionGenerations;
    std::vector<brokers::OptionInstrument> m_optionCatalog;
    std::map<std::string, double> m_spotPrices;
    std::map<std::string, double> m_lastRecenterSpot;
    std::map<std::string, double> m_strikeSteps;
    std::unordered_set<std::string> m_spotSeen;
    std::size_t m_reservedSpotSlots = 0;
    std::unordered_map<vc::OptionContractKey, vc::Instrument, vc::OptionContractKeyHash> m_contractInstruments;
    std::unordered_set<vc::OptionContractKey, vc::OptionContractKeyHash> m_requestedHistory;
    std::unordered_set<std::string> m_requestedGreeks;
    std::uint64_t m_optionQuoteUpdates = 0;
    std::chrono::steady_clock::time_point m_lastOptionQuoteLog{};
};

} // namespace vc::terminal
