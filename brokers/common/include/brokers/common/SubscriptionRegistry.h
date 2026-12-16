// Reusable generation-scoped subscription bookkeeping.
//
// Generation semantics match MarketDataSource: a generation identifies one
// chart/subscription lifecycle, callbacks must carry it unchanged, and an
// unsubscribe makes that generation permanently inactive until it is reused by
// a later subscribe. Broker adapters own the actual transport messages; this
// registry only stores the normalized subscription records safely.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace vc::brokers::common {

template <typename Subscription>
class SubscriptionRegistry {
public:
    using SubscriptionPtr = std::shared_ptr<Subscription>;

    void add(std::uint64_t generation, SubscriptionPtr subscription) {
        if (!subscription) return;
        std::lock_guard lock(m_mutex);
        m_cancelled.erase(generation);
        m_subscriptions[generation] = std::move(subscription);
    }

    [[nodiscard]] SubscriptionPtr find(std::uint64_t generation) const {
        std::lock_guard lock(m_mutex);
        const auto it = m_subscriptions.find(generation);
        return it == m_subscriptions.end() ? nullptr : it->second;
    }

    SubscriptionPtr remove(std::uint64_t generation) {
        std::lock_guard lock(m_mutex);
        const auto it = m_subscriptions.find(generation);
        if (it == m_subscriptions.end()) return nullptr;
        auto subscription = it->second;
        m_subscriptions.erase(it);
        return subscription;
    }

    void cancel(std::uint64_t generation) {
        std::lock_guard lock(m_mutex);
        m_cancelled.insert(generation);
    }

    void clearCancelled(std::uint64_t generation) {
        std::lock_guard lock(m_mutex);
        m_cancelled.erase(generation);
    }

    [[nodiscard]] bool cancelled(std::uint64_t generation) const {
        std::lock_guard lock(m_mutex);
        return m_cancelled.count(generation) != 0;
    }

    void clear() {
        std::lock_guard lock(m_mutex);
        m_subscriptions.clear();
        m_cancelled.clear();
    }

    [[nodiscard]] std::size_t size() const {
        std::lock_guard lock(m_mutex);
        return m_subscriptions.size();
    }

    // Invokes `visitor` for every active subscription. Shared pointers are
    // copied under the lock and the visitor runs after the lock is released,
    // so callbacks may safely subscribe/unsubscribe.
    template <typename Visitor>
    void forEach(Visitor&& visitor) const {
        std::vector<SubscriptionPtr> snapshot;
        {
            std::lock_guard lock(m_mutex);
            snapshot.reserve(m_subscriptions.size());
            for (const auto& [generation, subscription] : m_subscriptions) {
                (void)generation;
                if (subscription) snapshot.push_back(subscription);
            }
        }
        for (const auto& subscription : snapshot) visitor(subscription);
    }

private:
    mutable std::mutex m_mutex;
    std::unordered_map<std::uint64_t, SubscriptionPtr> m_subscriptions;
    std::unordered_set<std::uint64_t> m_cancelled;
};

} // namespace vc::brokers::common
