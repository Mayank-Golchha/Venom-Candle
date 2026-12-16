#pragma once

#include <chrono>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace vc::brokers {

// Broker-neutral disk cache for public instrument-master payloads. Each broker
// gets its own directory, so adapters can share the policy without sharing data.
class BrokerInstrumentMasterCache {
public:
    [[nodiscard]] static std::optional<std::string> loadFresh(
        std::string_view brokerId,
        std::chrono::hours maxAge = std::chrono::hours(24))
    {
        const auto path=cacheFile(brokerId);
        if(!path) return std::nullopt;
        std::lock_guard lock(mutex());
        std::error_code ec;
        const auto modified=std::filesystem::last_write_time(*path,ec);
        if(ec) return std::nullopt;
        const auto age=std::filesystem::file_time_type::clock::now()-modified;
        if(age<std::filesystem::file_time_type::duration::zero() ||
           age>std::chrono::duration_cast<std::filesystem::file_time_type::duration>(maxAge))
            return std::nullopt;
        std::ifstream input(*path,std::ios::binary);
        if(!input) return std::nullopt;
        std::string data((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
        if(data.empty()) return std::nullopt;
        return data;
    }

    [[nodiscard]] static std::optional<std::string> loadMostRecent(std::string_view brokerId)
    {
        const auto path=cacheFile(brokerId);
        if(!path) return std::nullopt;
        std::lock_guard lock(mutex());
        std::ifstream input(*path,std::ios::binary);
        if(!input) return std::nullopt;
        std::string data((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
        if(data.empty()) return std::nullopt;
        return data;
    }

    [[nodiscard]] static bool store(std::string_view brokerId, std::string_view data)
    {
        if(data.empty()) return false;
        const auto path=cacheFile(brokerId);
        if(!path) return false;
        std::lock_guard lock(mutex());
        std::error_code ec;
        std::filesystem::create_directories(path->parent_path(),ec);
        if(ec) return false;
        const auto nonce=std::chrono::steady_clock::now().time_since_epoch().count();
        auto temporary=*path;
        temporary += ".tmp."+std::to_string(nonce);
        {
            std::ofstream output(temporary,std::ios::binary|std::ios::trunc);
            if(!output) return false;
            output.write(data.data(),static_cast<std::streamsize>(data.size()));
            output.flush();
            if(!output.good()) {
                output.close();
                std::filesystem::remove(temporary,ec);
                return false;
            }
        }
        std::filesystem::remove(*path,ec);
        ec.clear();
        std::filesystem::rename(temporary,*path,ec);
        const bool renamed=!ec;
        if(!renamed) {
            ec.clear();
            std::filesystem::remove(temporary,ec);
        }
        return renamed;
    }

    static void discard(std::string_view brokerId)
    {
        const auto path=cacheFile(brokerId);
        if(!path) return;
        std::lock_guard lock(mutex());
        std::error_code ec;
        std::filesystem::remove(*path,ec);
    }

private:
    [[nodiscard]] static std::optional<std::filesystem::path> cacheFile(std::string_view brokerId)
    {
        if(brokerId.empty()) return std::nullopt;
        std::string safeId;
        safeId.reserve(brokerId.size());
        for(const unsigned char ch:brokerId) {
            if(std::isalnum(ch) || ch=='-' || ch=='_') safeId.push_back(static_cast<char>(std::tolower(ch)));
            else return std::nullopt;
        }

        std::filesystem::path root;
#if defined(_WIN32)
        if(const char* localAppData=std::getenv("LOCALAPPDATA");localAppData && *localAppData)
            root=localAppData;
        else if(const char* userProfile=std::getenv("USERPROFILE");userProfile && *userProfile)
            root=std::filesystem::path(userProfile)/"AppData"/"Local";
#elif defined(__APPLE__)
        if(const char* home=std::getenv("HOME");home && *home)
            root=std::filesystem::path(home)/"Library"/"Caches";
#else
        if(const char* xdgCache=std::getenv("XDG_CACHE_HOME");xdgCache && *xdgCache)
            root=xdgCache;
        else if(const char* home=std::getenv("HOME");home && *home)
            root=std::filesystem::path(home)/".cache";
#endif
        if(root.empty()) {
            std::error_code ec;
            root=std::filesystem::temp_directory_path(ec);
            if(ec) return std::nullopt;
        }
#if defined(_WIN32)
        return root/"VenomCandle"/"broker-masters"/safeId/"instrument-master.json";
#else
        return root/"venomcandle"/"broker-masters"/safeId/"instrument-master.json";
#endif
    }

    static std::mutex& mutex()
    {
        static std::mutex value;
        return value;
    }
};

} // namespace vc::brokers
