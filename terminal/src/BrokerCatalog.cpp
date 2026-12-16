#include "BrokerCatalog.h"

#include <SDL3/SDL.h>

#include <png.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

#include "BrokerFactory.h"
#include "core/UserPaths.h"
#include "nlohmann/json.hpp"

namespace vc::terminal {

namespace {

std::vector<CredentialField> credentialFields(const std::filesystem::path& folder)
{
    std::ifstream input(folder / "credentials.schema.json", std::ios::binary);
    if (!input) return {};
    try {
        const auto schema = nlohmann::json::parse(input);
        if (!schema.is_object() || !schema.contains("fields") || !schema["fields"].is_array()) return {};
        std::vector<CredentialField> fields;
        for (const auto& item : schema["fields"]) {
            if (!item.is_object()) continue;
            CredentialField field;
            field.key = item.value("key", std::string{});
            field.label = item.value("label", field.key);
            field.hint = item.value("hint", std::string{});
            field.secret = item.value("secret", false);
            field.required = item.value("required", false);
            field.advanced = item.value("advanced", false);
            if (!field.key.empty()) fields.push_back(std::move(field));
        }
        return fields;
    } catch (...) {
        return {};
    }
}

std::string lower(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (char c : text) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

std::filesystem::path findLogo(const std::filesystem::path& folder)
{
    const char* names[] = {"Logo.png", "logo.png", "LOGO.png", "Logo.PNG", "logo.PNG"};
    for (const char* name : names) {
        std::error_code error;
        const std::filesystem::path candidate = folder / name;
        if (std::filesystem::is_regular_file(candidate, error)) return candidate;
    }
    return {};
}

std::string valueToString(const nlohmann::json& value)
{
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number_integer()) return std::to_string(value.get<long long>());
    if (value.is_number_unsigned()) return std::to_string(value.get<unsigned long long>());
    if (value.is_boolean()) return value.get<bool>() ? "true" : "false";
    return {};
}

} // namespace

std::string prettyName(std::string_view id)
{
    std::string out;
    out.reserve(id.size() + 4);
    bool capitalise = true;
    for (char c : id) {
        if (c == '-' || c == '_' || c == '.') {
            out.push_back(' ');
            capitalise = true;
            continue;
        }
        out.push_back(capitalise ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c);
        capitalise = false;
    }
    return out;
}

std::vector<BrokerEntry> scanBrokers(const std::filesystem::path& brokersRoot)
{
    std::vector<BrokerEntry> entries;
    std::error_code error;
    if (!std::filesystem::is_directory(brokersRoot, error)) return entries;

    for (std::filesystem::directory_iterator it(brokersRoot, error), end; it != end; it.increment(error)) {
        if (error) break;
        if (!it->is_directory()) continue;

        BrokerEntry entry;
        entry.id = it->path().filename().string();
        if (entry.id.empty() || entry.id == "template" || entry.id == "include") continue;

        entry.folder = it->path();
        entry.logoPath = findLogo(entry.folder);
        if (!std::filesystem::is_regular_file(entry.folder / "broker.json") || !std::filesystem::is_regular_file(entry.folder / "credentials.schema.json")) continue;

        entry.supported = brokerAdapterAvailable(entry.id);
        entry.name = prettyName(entry.id);
        entry.tagline = entry.supported ? "Broker connection available" : "Broker adapter not connected yet";
        try {
            std::ifstream metadataFile(entry.folder / "broker.json", std::ios::binary);
            if (metadataFile) {
                const auto metadata = nlohmann::json::parse(metadataFile);
                entry.name = metadata.value("display_name", entry.name);
                entry.tagline = metadata.value("tagline", entry.tagline);
            }
        } catch (...) {}
        entry.fields = credentialFields(entry.folder);
        entries.push_back(std::move(entry));
    }

    std::sort(entries.begin(), entries.end(), [](const BrokerEntry& a, const BrokerEntry& b) {
        if (a.supported != b.supported) return a.supported;
        return lower(a.name) < lower(b.name);
    });
    return entries;
}

std::filesystem::path credentialsPath(const BrokerEntry& entry)
{
    return vc::userDataDirectory() / "brokers" / entry.id / "credentials.json";
}

std::map<std::string, std::string> loadCredentialValues(const std::filesystem::path& file)
{
    std::map<std::string, std::string> values;
    std::ifstream stream(file, std::ios::binary);
    if (!stream) return values;

    const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    if (text.empty()) return values;

    nlohmann::json doc;
    try {
        doc = nlohmann::json::parse(text.begin(), text.end());
    } catch (const std::exception&) {
        return values;
    }
    if (!doc.is_object()) return values;

    for (auto it = doc.begin(); it != doc.end(); ++it) {
        std::string value = valueToString(it.value());
        if (!value.empty()) values[it.key()] = std::move(value);
    }
    return values;
}

bool hasSavedCredentials(const BrokerEntry& entry)
{
    const auto values = loadCredentialValues(credentialsPath(entry));
    const auto apiKey = values.find("api_key");
    const auto client = values.find("client_code");
    return apiKey != values.end() && !apiKey->second.empty()
        && client != values.end() && !client->second.empty();
}

std::string credentialsJson(const std::map<std::string, std::string>& values)
{
    nlohmann::json doc = nlohmann::json::object();
    for (const auto& [key, value] : values) {
        if (!value.empty()) doc[key] = value;
    }
    return doc.dump(2);
}

bool saveCredentialValues(const std::filesystem::path& file,
                          const std::map<std::string, std::string>& values)
{
    std::error_code error;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), error);

    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    if (!stream) return false;
    stream << credentialsJson(values);
    stream << '\n';
    return stream.good();
}

SDL_Texture* loadPngTexture(SDL_Renderer* renderer, const std::filesystem::path& path)
{
    if (renderer == nullptr || path.empty()) return nullptr;

    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&image, path.string().c_str())) return nullptr;

    image.format = PNG_FORMAT_RGBA;
    std::vector<png_byte> pixels(PNG_IMAGE_SIZE(image));
    if (!png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr)) {
        png_image_free(&image);
        return nullptr;
    }

    SDL_Texture* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                             SDL_TEXTUREACCESS_STATIC,
                                             static_cast<int>(image.width),
                                             static_cast<int>(image.height));
    if (texture != nullptr) {
        SDL_UpdateTexture(texture, nullptr, pixels.data(), image.width * 4);
        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
    }
    png_image_free(&image);
    return texture;
}

} // namespace vc::terminal
