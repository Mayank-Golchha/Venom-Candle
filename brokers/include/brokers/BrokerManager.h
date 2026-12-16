#pragma once

#include <algorithm>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "brokers/BrokerAdapter.h"

namespace vc::brokers {

struct BrokerInfo {
    std::string id;
    std::string name;
    std::string logo;
    BrokerCapabilities capabilities;
};

// Non-owning broker registry. Keep each adapter alive for as long as its
// connection is registered or used by a chart. A connection is a stable,
// broker-specific MarketDataSource suitable for Chart::setMarket().
class BrokerManager {
public:
    class Connection final : public MarketDataSource {
    public:
        explicit Connection(BrokerAdapter& adapter) noexcept : m_adapter(adapter) {}

        [[nodiscard]] BrokerAdapter& adapter() const noexcept { return m_adapter; }
        [[nodiscard]] BrokerCapabilities capabilities() const noexcept {
            return m_adapter.capabilities();
        }
        void setDataCallbacks(BrokerDataCallbacks callbacks) {
            m_adapter.setDataCallbacks(std::move(callbacks));
        }
        void clearDataCallbacks() { m_adapter.setDataCallbacks({}); }
        void requestHistory(const MarketHistoryRequest& request,
                            HistoryCallback callback) override {
            m_adapter.requestHistory(request, std::move(callback));
        }
        void subscribeLive(const std::string& symbol, std::uint64_t generation,
                           LiveCallback callback) override {
            m_adapter.subscribeLive(symbol, generation, std::move(callback));
        }
        void subscribeLive(const Instrument& instrument, std::uint64_t generation,
                           LiveCallback callback) override {
            m_adapter.subscribeLive(instrument, generation, std::move(callback));
        }
        void unsubscribe(std::uint64_t generation) noexcept override {
            m_adapter.unsubscribe(generation);
        }

    private:
        BrokerAdapter& m_adapter;
    };

    // Adapter pointers are non-owning; duplicate or empty IDs are rejected.
    bool add(BrokerAdapter& adapter) {
        const auto id = adapter.brokerId();
        if (id.empty()) return false;
        std::lock_guard lock(m_mutex);
        if (m_connections.contains(std::string(id))) return false;
        auto connection = std::make_unique<Connection>(adapter);
        m_connections.emplace(std::string(id), std::move(connection));
        return true;
    }

    // Remove only after all charts using this connection have stopped or
    // switched their subscriptions.
    bool remove(std::string_view id) {
        std::lock_guard lock(m_mutex);
        return m_connections.erase(std::string(id)) != 0;
    }

    [[nodiscard]] Connection* connection(std::string_view id) noexcept {
        std::lock_guard lock(m_mutex);
        const auto it = m_connections.find(std::string(id));
        return it == m_connections.end() ? nullptr : it->second.get();
    }

    // Capabilities are queried live from the registered adapter. Returns
    // nullopt for an unknown broker id.
    [[nodiscard]] std::optional<BrokerCapabilities> capabilities(std::string_view id) const {
        std::lock_guard lock(m_mutex);
        const auto it = m_connections.find(std::string(id));
        if (it == m_connections.end()) return std::nullopt;
        return it->second->capabilities();
    }

    [[nodiscard]] std::vector<BrokerInfo> brokers() const {
        std::lock_guard lock(m_mutex);
        std::vector<BrokerInfo> result;
        result.reserve(m_connections.size());
        for (const auto& [id, connection] : m_connections) {
            const auto& adapter = connection->adapter();
            result.push_back({id, std::string(adapter.displayName()),
                              std::string(adapter.logoPath()), adapter.capabilities()});
        }
        std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
            return a.name < b.name;
        });
        return result;
    }

private:
    mutable std::mutex m_mutex;
    std::unordered_map<std::string, std::unique_ptr<Connection>> m_connections;
};

} // namespace vc::brokers
