#pragma once

#include "BrokerCatalog.h"

#include <filesystem>
#include <map>
#include <string>

namespace vc::terminal {

struct LoginResult {
    std::string brokerId;
    std::map<std::string, std::string> values;
};

// Runs the broker picker and credential form. Returns false when the user
// closes the window; credentials are only saved after an explicit login click.
bool runLoginScreen(const std::filesystem::path& brokersRoot, LoginResult& result);

} // namespace vc::terminal
