// Broker discovery + schema-driven credential fields for the login page.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Renderer;
struct SDL_Texture;

namespace vc::terminal {

struct CredentialField {
    std::string key;      // credentials.json key
    std::string label;    // form label
    std::string hint;     // input placeholder
    bool secret = false;  // masked by default
    bool required = false;
    bool advanced = false; // hidden behind "Advanced"
};

struct BrokerEntry {
    std::string id;       // folder name, also BrokerManager id
    std::string name;     // display name
    std::string tagline;  // short subtitle on the card
    std::filesystem::path folder;
    std::filesystem::path logoPath;
    std::vector<CredentialField> fields;
    bool supported = false;
};

// Scans `brokersRoot` for broker folders containing credentials.json. A PNG
// logo is optional; the login screen falls back to the broker's initial.
std::vector<BrokerEntry> scanBrokers(const std::filesystem::path& brokersRoot);

// "angel_one" -> "Angel One".
std::string prettyName(std::string_view id);

std::filesystem::path credentialsPath(const BrokerEntry& entry);

// True when the broker's credentials.json already has the required identity.
bool hasSavedCredentials(const BrokerEntry& entry);

std::map<std::string, std::string> loadCredentialValues(const std::filesystem::path& file);

// Writes only non-empty values. The file is local configuration and is
// protected by brokers/.gitignore.
bool saveCredentialValues(const std::filesystem::path& file,
                          const std::map<std::string, std::string>& values);

std::string credentialsJson(const std::map<std::string, std::string>& values);

// Decodes a PNG with libpng and uploads it as an SDL texture. Returns nullptr
// on failure. The caller owns the texture.
SDL_Texture* loadPngTexture(SDL_Renderer* renderer, const std::filesystem::path& path);

} // namespace vc::terminal
