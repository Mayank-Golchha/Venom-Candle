#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace vc::terminal {

struct OptionSymbol {
    std::string name;
    std::string symbol;
    std::string exchange;
};

std::vector<OptionSymbol> loadOptionSymbols(const std::filesystem::path& file);

} // namespace vc::terminal
