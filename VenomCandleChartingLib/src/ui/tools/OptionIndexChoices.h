#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

#include "data/Instrument.h"

namespace vc {

struct OptionIndexChoice {
    const char* label = nullptr;
    const Instrument* instrument = nullptr;
};

inline std::string normalizeOptionIndexName(std::string_view text)
{
    if (const auto colon = text.rfind(':'); colon != std::string_view::npos) text.remove_prefix(colon + 1);
    std::string normalized;
    normalized.reserve(text.size());
    for (const unsigned char c : text)
        if (std::isalnum(c)) normalized.push_back(static_cast<char>(std::toupper(c)));
    constexpr std::string_view suffix = "INDEX";
    if (normalized.size() > suffix.size() && normalized.ends_with(suffix))
        normalized.resize(normalized.size() - suffix.size());
    return normalized;
}

inline std::vector<OptionIndexChoice> optionIndexChoices(const InstrumentCatalog& catalog)
{
    struct Definition {
        const char* label;
        const char* preferredExchange;
        std::array<std::string_view, 3> aliases;
    };
    static constexpr std::array<Definition, 4> definitions{{
        {"NIFTY", "NSE", {"NIFTY", "NIFTY50", {}}},
        {"BANKNIFTY", "NSE", {"BANKNIFTY", "NIFTYBANK", {}}},
        {"SENSEX", "BSE", {"SENSEX", "BSESENSEX", {}}},
        {"FINNIFTY", "NSE", {"FINNIFTY", "NIFTYFIN", "NIFTYFINANCIALSERVICES"}}
    }};

    std::vector<OptionIndexChoice> choices;
    choices.reserve(definitions.size());
    for (const auto& definition : definitions) {
        const Instrument* selected = nullptr;
        for (const auto& instrument : catalog.all()) {
            if (!instrument.isIndex) continue;
            const auto symbol = normalizeOptionIndexName(instrument.symbol);
            const auto name = normalizeOptionIndexName(instrument.name);
            const bool matches = std::any_of(definition.aliases.begin(), definition.aliases.end(), [&](std::string_view alias) {
                return !alias.empty() && (symbol == alias || name == alias);
            });
            if (!matches) continue;
            if (!selected || instrument.exchange == definition.preferredExchange) selected = &instrument;
            if (selected == &instrument && instrument.exchange == definition.preferredExchange) break;
        }
        if (selected) choices.push_back({definition.label, selected});
    }
    return choices;
}

} // namespace vc
