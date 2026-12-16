#pragma once

#include <filesystem>
#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace vc::brokers::common {

// Release builds ship the public CA bundle beside the executables. Keep the
// system defaults as a development fallback when the bundle is not present.
inline std::filesystem::path bundledCaBundlePath()
{
#ifdef _WIN32
    std::wstring executablePath(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executablePath.data(),
                                             static_cast<DWORD>(executablePath.size()));
    if (length == 0 || length >= executablePath.size()) return {};
    executablePath.resize(length);

    const auto candidate = std::filesystem::path(executablePath).parent_path() / L"cacert.pem";
    std::error_code error;
    if (std::filesystem::is_regular_file(candidate, error)) return candidate;
#endif
    return {};
}

inline std::string caBundlePathString(const std::filesystem::path& path)
{
    const auto encoded = path.u8string();
    return {reinterpret_cast<const char*>(encoded.data()), encoded.size()};
}

inline std::filesystem::path caBundlePathFromUtf8(const std::string& path)
{
    const auto* begin = reinterpret_cast<const char8_t*>(path.data());
    return std::filesystem::path(std::u8string(begin, begin + path.size()));
}

} // namespace vc::brokers::common
