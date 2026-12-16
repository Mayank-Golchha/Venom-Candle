#include "brokers/common/Totp.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

#include <openssl/evp.h>
#include <openssl/hmac.h>

namespace vc::brokers::common {

void wipeSecret(std::string& value) noexcept {
    std::fill(value.begin(), value.end(), '\0');
    value.clear();
}

bool generateTotp(std::string_view base32Secret, std::string& code, std::string& error) {
    code.clear();
    error.clear();

    std::vector<unsigned char> keyBytes;
    unsigned int accumulator = 0;
    int bits = 0;
    for (const unsigned char raw : base32Secret) {
        if (raw == '=' || std::isspace(raw) || raw == '-') continue;
        const unsigned char ch = static_cast<unsigned char>(std::toupper(raw));
        int value = -1;
        if (ch >= 'A' && ch <= 'Z') value = ch - 'A';
        else if (ch >= '2' && ch <= '7') value = ch - '2' + 26;
        if (value < 0) {
            std::fill(keyBytes.begin(), keyBytes.end(), 0);
            error = "TOTP secret must be Base32 (A-Z and 2-7).";
            return false;
        }
        accumulator = (accumulator << 5) | static_cast<unsigned int>(value);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            keyBytes.push_back(static_cast<unsigned char>((accumulator >> bits) & 0xffu));
        }
    }
    accumulator = 0;
    if (keyBytes.empty()) {
        error = "Enter the Base32 TOTP secret from your authenticator setup.";
        return false;
    }
    if (keyBytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        std::fill(keyBytes.begin(), keyBytes.end(), 0);
        error = "TOTP secret is too long.";
        return false;
    }

    const auto unixSeconds = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::uint64_t counter = static_cast<std::uint64_t>(std::max<std::int64_t>(0, unixSeconds) / 30);
    std::array<unsigned char, 8> counterBytes{};
    for (int i = 7; i >= 0; --i) {
        counterBytes[static_cast<std::size_t>(i)] = static_cast<unsigned char>(counter & 0xffu);
        counter >>= 8;
    }

    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digestLength = 0;
    const bool hmacOk = HMAC(EVP_sha1(), keyBytes.data(), static_cast<int>(keyBytes.size()),
                             counterBytes.data(), counterBytes.size(), digest.data(), &digestLength) != nullptr;
    std::fill(keyBytes.begin(), keyBytes.end(), 0);
    if (!hmacOk || digestLength < 20) {
        std::fill(digest.begin(), digest.end(), 0);
        std::fill(counterBytes.begin(), counterBytes.end(), 0);
        error = "Could not calculate the TOTP code.";
        return false;
    }

    const std::size_t offset = digest[digestLength - 1] & 0x0fu;
    const std::uint32_t binary = (static_cast<std::uint32_t>(digest[offset] & 0x7fu) << 24) |
        (static_cast<std::uint32_t>(digest[offset + 1]) << 16) |
        (static_cast<std::uint32_t>(digest[offset + 2]) << 8) |
        (static_cast<std::uint32_t>(digest[offset + 3]));
    char formatted[7]{};
    std::snprintf(formatted, sizeof(formatted), "%06u", binary % 1'000'000u);
    code = formatted;
    std::fill(digest.begin(), digest.end(), 0);
    std::fill(counterBytes.begin(), counterBytes.end(), 0);
    return true;
}

} // namespace vc::brokers::common
