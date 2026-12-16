// Compiled broker adapter registry.
//
// A host asks the registry for an adapter by stable broker id. Adding a broker
// means adding its factory once (or using VC_REGISTER_BROKER in its translation
// unit) instead of editing terminal/UI startup code in several places.
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "brokers/BrokerAdapter.h"

namespace vc::brokers {

class BrokerRegistry {
public:
    using Factory = std::function<std::unique_ptr<BrokerAdapter>()>;

    static BrokerRegistry& instance() {
        static BrokerRegistry registry;
        return registry;
    }

    bool add(std::string id, Factory factory) {
        if (id.empty() || !factory) return false;
        std::lock_guard lock(m_mutex);
        return m_factories.emplace(std::move(id), std::move(factory)).second;
    }

    [[nodiscard]] bool available(std::string_view id) const {
        std::lock_guard lock(m_mutex);
        return m_factories.find(std::string(id)) != m_factories.end();
    }

    [[nodiscard]] std::unique_ptr<BrokerAdapter> create(std::string_view id) const {
        Factory factory;
        {
            std::lock_guard lock(m_mutex);
            const auto it = m_factories.find(std::string(id));
            if (it == m_factories.end()) return {};
            factory = it->second;
        }
        return factory();
    }

    [[nodiscard]] std::vector<std::string> ids() const {
        std::lock_guard lock(m_mutex);
        std::vector<std::string> result;
        result.reserve(m_factories.size());
        for (const auto& [id, factory] : m_factories) {
            (void)factory;
            result.push_back(id);
        }
        return result;
    }

private:
    mutable std::mutex m_mutex;
    std::unordered_map<std::string, Factory> m_factories;
};

// Convenience self-registration for hosts that link a broker translation unit
// directly (not through a static archive that the linker can discard).
struct BrokerRegistration {
    BrokerRegistration(std::string id, BrokerRegistry::Factory factory) {
        BrokerRegistry::instance().add(std::move(id), std::move(factory));
    }
};

#define VC_REGISTER_BROKER(id, type) \
    namespace { \
    const ::vc::brokers::BrokerRegistration vc_broker_registration_##type( \
        id, [] { return std::make_unique<type>(); }); \
    }

} // namespace vc::brokers
