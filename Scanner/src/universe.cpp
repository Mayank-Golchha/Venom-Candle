#include "venom/scanner/universe.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <unordered_set>

namespace vc::scanner {
namespace {

std::string upper(std::string_view text)
{
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

} // namespace

Universe::Universe(std::string name, std::vector<InstrumentId> ids)
    : m_name(std::move(name)), m_ids(std::move(ids))
{
    sortUnique();
}

Universe Universe::fromSymbols(std::string name, std::vector<std::string> symbols)
{
    Universe universe;
    universe.m_name = std::move(name);
    universe.m_symbols = std::move(symbols);
    return universe;
}

Universe Universe::fromIds(std::string name, std::vector<InstrumentId> ids)
{
    return Universe(std::move(name), std::move(ids));
}

void Universe::sortUnique()
{
    std::sort(m_ids.begin(), m_ids.end());
    m_ids.erase(std::unique(m_ids.begin(), m_ids.end()), m_ids.end());
}

bool Universe::contains(InstrumentId id) const noexcept
{
    return std::binary_search(m_ids.begin(), m_ids.end(), id);
}

void Universe::add(InstrumentId id)
{
    if (id == kInvalidInstrument) return;
    auto it = std::lower_bound(m_ids.begin(), m_ids.end(), id);
    if (it == m_ids.end() || *it != id) m_ids.insert(it, id);
}

void Universe::remove(InstrumentId id)
{
    auto it = std::lower_bound(m_ids.begin(), m_ids.end(), id);
    if (it != m_ids.end() && *it == id) m_ids.erase(it);
}

Universe Universe::resolve(const MarketDataStore& market) const
{
    Universe out;
    out.m_name = m_name;
    out.m_ids = m_ids;
    for (const auto& symbol : m_symbols) {
        InstrumentId id = market.findSymbol(symbol);
        if (id != kInvalidInstrument) out.m_ids.push_back(id);
    }
    out.sortUnique();
    return out;
}

Universe Universe::unite(const Universe& other) const
{
    Universe out;
    out.m_name = m_name.empty() ? other.m_name : m_name;
    out.m_ids.reserve(m_ids.size() + other.m_ids.size());
    out.m_ids.insert(out.m_ids.end(), m_ids.begin(), m_ids.end());
    out.m_ids.insert(out.m_ids.end(), other.m_ids.begin(), other.m_ids.end());
    out.m_symbols = m_symbols;
    out.m_symbols.insert(out.m_symbols.end(), other.m_symbols.begin(), other.m_symbols.end());
    out.sortUnique();
    return out;
}

Universe Universe::intersect(const Universe& other) const
{
    Universe out;
    out.m_name = m_name;
    std::set_intersection(m_ids.begin(), m_ids.end(), other.m_ids.begin(), other.m_ids.end(),
                          std::back_inserter(out.m_ids));
    return out;
}

Universe Universe::exclude(const Universe& other) const
{
    Universe out;
    out.m_name = m_name;
    std::set_difference(m_ids.begin(), m_ids.end(), other.m_ids.begin(), other.m_ids.end(),
                        std::back_inserter(out.m_ids));
    return out;
}

void UniverseTimeline::add(TimestampNs effectiveFrom, Universe universe)
{
    auto it = std::lower_bound(m_entries.begin(), m_entries.end(), effectiveFrom,
                               [](const auto& entry, TimestampNs time) {
                                   return entry.first < time;
                               });
    if (it != m_entries.end() && it->first == effectiveFrom) {
        it->second = std::move(universe);
    } else {
        m_entries.insert(it, {effectiveFrom, std::move(universe)});
    }
}

const Universe& UniverseTimeline::at(TimestampNs timestamp) const
{
    static const Universe empty;
    if (m_entries.empty()) return empty;
    auto it = std::upper_bound(m_entries.begin(), m_entries.end(), timestamp,
                               [](TimestampNs time, const auto& entry) {
                                   return time < entry.first;
                               });
    if (it == m_entries.begin()) return empty;
    return std::prev(it)->second;
}

UniverseManager::UniverseManager()
{
    constexpr std::string_view names[] = {
        kNifty50, kNifty100, kNifty200, kNifty500, kBankNifty, kNiftyIt, kNiftyAuto,
        kNiftyFmcg, kNiftyPharma, kNiftyMetal, kNiftyEnergy, kNiftyPsb,
        kNiftyMidcap150, kNiftySmallcap250, kSensex, kBse500
    };
    for (std::string_view name : names) {
        Spec spec;
        spec.name = std::string(name);
        m_specs.emplace(spec.name, std::move(spec));
    }
}

void UniverseManager::define(std::string name,
                             std::vector<std::string> symbols,
                             std::string base,
                             std::vector<std::string> include,
                             std::vector<std::string> exclude,
                             std::string filter)
{
    Spec& spec = m_specs[name];
    spec.name = name;
    spec.symbols = std::move(symbols);
    spec.base = std::move(base);
    spec.include = std::move(include);
    spec.exclude = std::move(exclude);
    spec.filter = std::move(filter);
    spec.defined = true;
}

void UniverseManager::defineIds(std::string name, std::vector<InstrumentId> ids)
{
    Spec& spec = m_specs[name];
    spec.name = name;
    spec.ids = std::move(ids);
    spec.defined = true;
}

void UniverseManager::clear(std::string_view name)
{
    auto it = m_specs.find(std::string(name));
    if (it == m_specs.end()) return;
    it->second.symbols.clear();
    it->second.ids.clear();
    it->second.include.clear();
    it->second.exclude.clear();
    it->second.base.clear();
    it->second.filter.clear();
    it->second.defined = false;
}

bool UniverseManager::has(std::string_view name) const
{
    return findSpec(name) != nullptr;
}

bool UniverseManager::isDefined(std::string_view name) const
{
    const Spec* spec = findSpec(name);
    return spec && spec->defined;
}

std::vector<std::string> UniverseManager::names() const
{
    std::vector<std::string> out;
    out.reserve(m_specs.size());
    for (const auto& [name, spec] : m_specs) out.push_back(name);
    std::sort(out.begin(), out.end());
    return out;
}

const std::string& UniverseManager::filter(std::string_view name) const
{
    static const std::string empty;
    const Spec* spec = findSpec(name);
    return spec ? spec->filter : empty;
}

const UniverseManager::Spec* UniverseManager::findSpec(std::string_view name) const
{
    auto it = m_specs.find(std::string(name));
    if (it != m_specs.end()) return &it->second;
    const std::string upperName = upper(name);
    it = m_specs.find(upperName);
    return it == m_specs.end() ? nullptr : &it->second;
}

UniverseResolution UniverseManager::resolve(std::string_view name,
                                             const MarketDataStore& market) const
{
    std::vector<std::string> visiting;
    return resolveImpl(name, market, 0, visiting);
}

Universe UniverseManager::resolveOrEmpty(std::string_view name,
                                          const MarketDataStore& market) const
{
    return resolve(name, market).universe;
}

UniverseResolution UniverseManager::resolveImpl(std::string_view name,
                                                 const MarketDataStore& market,
                                                 int depth,
                                                 std::vector<std::string>& visiting) const
{
    UniverseResolution result;
    const Spec* spec = findSpec(name);
    if (!spec) {
        result.universe = Universe(std::string(name), {});
        return result;
    }
    if (depth > 8 || std::find(visiting.begin(), visiting.end(), spec->name) != visiting.end()) {
        result.universe = Universe(spec->name, {});
        return result;
    }
    visiting.push_back(spec->name);

    result.defined = spec->defined;
    std::vector<InstrumentId> ids = spec->ids;
    if (!spec->base.empty()) {
        UniverseResolution base = resolveImpl(spec->base, market, depth + 1, visiting);
        result.defined = result.defined || base.defined;
        ids.insert(ids.end(), base.universe.ids().begin(), base.universe.ids().end());
        result.missingSymbols.insert(result.missingSymbols.end(),
                                     base.missingSymbols.begin(), base.missingSymbols.end());
    }
    for (const auto& symbol : spec->symbols) {
        InstrumentId id = market.findSymbol(symbol);
        if (id == kInvalidInstrument) result.missingSymbols.push_back(symbol);
        else ids.push_back(id);
    }
    for (const auto& symbol : spec->include) {
        InstrumentId id = market.findSymbol(symbol);
        if (id == kInvalidInstrument) result.missingSymbols.push_back(symbol);
        else ids.push_back(id);
    }
    Universe universe(spec->name, std::move(ids));
    for (const auto& symbol : spec->exclude) {
        InstrumentId id = market.findSymbol(symbol);
        if (id != kInvalidInstrument) universe.remove(id);
    }
    result.universe = std::move(universe);
    visiting.pop_back();
    return result;
}

void UniverseManager::setTimeline(std::string name, UniverseTimeline timeline)
{
    Spec& spec = m_specs[name];
    spec.name = name;
    spec.timeline = std::move(timeline);
    spec.defined = true;
}

const UniverseTimeline* UniverseManager::timeline(std::string_view name) const
{
    const Spec* spec = findSpec(name);
    return spec && !spec->timeline.empty() ? &spec->timeline : nullptr;
}

} // namespace vc::scanner
