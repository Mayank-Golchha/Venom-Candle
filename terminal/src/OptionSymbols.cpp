#include "OptionSymbols.h"

#include <fstream>

#include "nlohmann/json.hpp"

namespace vc::terminal {

std::vector<OptionSymbol> loadOptionSymbols(const std::filesystem::path& file)
{
    std::ifstream input(file, std::ios::binary);
    if (!input) return {};
    try {
        const auto root = nlohmann::json::parse(input);
        if (!root.is_object() || !root.contains("symbols") || !root["symbols"].is_array()) return {};
        std::vector<OptionSymbol> symbols;
        for (const auto& item : root["symbols"]) {
            if (!item.is_object()) continue;
            OptionSymbol symbol;
            symbol.name = item.value("name", std::string{});
            symbol.symbol = item.value("symbol", std::string{});
            symbol.exchange = item.value("exchange", std::string{});
            if (!symbol.name.empty() && !symbol.symbol.empty() && !symbol.exchange.empty())
                symbols.push_back(std::move(symbol));
        }
        return symbols;
    } catch (...) {
        return {};
    }
}

} // namespace vc::terminal
