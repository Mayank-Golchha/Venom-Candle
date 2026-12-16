#pragma once

#include "venom/scanner/market_data.h"
#include "venom/scanner/result.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace vc::scanner {

// Canonical universe names. They are only names: constituents are always
// supplied by the host (config or UniverseManager::define*). No index
// constituents are hardcoded in the scanner.
inline constexpr std::string_view kNifty50 = "NIFTY50";
inline constexpr std::string_view kNifty100 = "NIFTY100";
inline constexpr std::string_view kNifty200 = "NIFTY200";
inline constexpr std::string_view kNifty500 = "NIFTY500";
inline constexpr std::string_view kBankNifty = "BANKNIFTY";
inline constexpr std::string_view kNiftyIt = "NIFTYIT";
inline constexpr std::string_view kNiftyAuto = "NIFTYAUTO";
inline constexpr std::string_view kNiftyFmcg = "NIFTYFMCG";
inline constexpr std::string_view kNiftyPharma = "NIFTYPHARMA";
inline constexpr std::string_view kNiftyMetal = "NIFTYMETAL";
inline constexpr std::string_view kNiftyEnergy = "NIFTYENERGY";
inline constexpr std::string_view kNiftyPsb = "NIFTYPSUBANK";
inline constexpr std::string_view kNiftyMidcap150 = "NIFTYMIDCAP150";
inline constexpr std::string_view kNiftySmallcap250 = "NIFTYSMALLCAP250";
inline constexpr std::string_view kSensex = "SENSEX";
inline constexpr std::string_view kBse500 = "BSE500";

class Universe {
public:
    Universe() = default;
    Universe(std::string name, std::vector<InstrumentId> ids);

    [[nodiscard]] static Universe fromSymbols(std::string name, std::vector<std::string> symbols);
    [[nodiscard]] static Universe fromIds(std::string name, std::vector<InstrumentId> ids);

    [[nodiscard]] const std::string& name() const noexcept { return m_name; }
    [[nodiscard]] const std::vector<InstrumentId>& ids() const noexcept { return m_ids; }
    [[nodiscard]] const std::vector<std::string>& symbols() const noexcept { return m_symbols; }
    [[nodiscard]] std::span<const InstrumentId> span() const noexcept { return m_ids; }
    [[nodiscard]] bool empty() const noexcept { return m_ids.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return m_ids.size(); }
    [[nodiscard]] bool contains(InstrumentId id) const noexcept;

    // Resolves the supplied symbol list against the host's instrument master.
    [[nodiscard]] Universe resolve(const MarketDataStore& market) const;

    void add(InstrumentId id);
    void remove(InstrumentId id);
    void sortUnique();

    [[nodiscard]] Universe unite(const Universe& other) const;
    [[nodiscard]] Universe intersect(const Universe& other) const;
    [[nodiscard]] Universe exclude(const Universe& other) const;

    [[nodiscard]] Universe operator|(const Universe& other) const { return unite(other); }
    [[nodiscard]] Universe operator&(const Universe& other) const { return intersect(other); }
    [[nodiscard]] Universe operator-(const Universe& other) const { return exclude(other); }

private:
    std::string m_name;
    std::vector<InstrumentId> m_ids;
    std::vector<std::string> m_symbols;
};

// Historical universe membership. `at()` returns the membership effective at
// the supplied timestamp, which prevents survivorship bias in backtests.
class UniverseTimeline {
public:
    void add(TimestampNs effectiveFrom, Universe universe);
    [[nodiscard]] const Universe& at(TimestampNs timestamp) const;
    [[nodiscard]] bool empty() const noexcept { return m_entries.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return m_entries.size(); }
    [[nodiscard]] const std::vector<std::pair<TimestampNs, Universe>>& entries() const noexcept { return m_entries; }

private:
    std::vector<std::pair<TimestampNs, Universe>> m_entries;
};

struct UniverseResolution {
    Universe universe;
    std::vector<std::string> missingSymbols;
    bool defined = false;
};

class UniverseManager {
public:
    UniverseManager();

    // Symbol lists are supplied by the backend. `base` can name another
    // universe; include/exclude lists are applied after the base union.
    void define(std::string name,
                std::vector<std::string> symbols,
                std::string base = {},
                std::vector<std::string> include = {},
                std::vector<std::string> exclude = {},
                std::string filter = {});
    void defineIds(std::string name, std::vector<InstrumentId> ids);
    void clear(std::string_view name);

    [[nodiscard]] bool has(std::string_view name) const;
    [[nodiscard]] bool isDefined(std::string_view name) const;
    [[nodiscard]] std::vector<std::string> names() const;
    [[nodiscard]] const std::string& filter(std::string_view name) const;

    [[nodiscard]] UniverseResolution resolve(std::string_view name,
                                             const MarketDataStore& market) const;
    [[nodiscard]] Universe resolveOrEmpty(std::string_view name,
                                          const MarketDataStore& market) const;

    void setTimeline(std::string name, UniverseTimeline timeline);
    [[nodiscard]] const UniverseTimeline* timeline(std::string_view name) const;

private:
    struct Spec {
        std::string name;
        std::vector<std::string> symbols;
        std::vector<InstrumentId> ids;
        std::vector<std::string> include;
        std::vector<std::string> exclude;
        std::string base;
        std::string filter;
        bool defined = false;
        UniverseTimeline timeline;
    };

    [[nodiscard]] const Spec* findSpec(std::string_view name) const;
    [[nodiscard]] UniverseResolution resolveImpl(std::string_view name,
                                                 const MarketDataStore& market,
                                                 int depth,
                                                 std::vector<std::string>& visiting) const;

    std::unordered_map<std::string, Spec> m_specs;
};

} // namespace vc::scanner
