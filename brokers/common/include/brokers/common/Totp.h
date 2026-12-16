// Broker-neutral authentication helpers shared by adapters that use TOTP.
#pragma once

#include <string>
#include <string_view>

namespace vc::brokers::common {

// Generates a 6-digit RFC 6238 TOTP code from a Base32 secret. Returns false
// with a non-secret diagnostic in `error` on malformed input. The secret is
// never logged.
[[nodiscard]] bool generateTotp(std::string_view base32Secret,
                                std::string& code,
                                std::string& error);

// Best-effort overwrite before releasing a secret-bearing string.
void wipeSecret(std::string& value) noexcept;

} // namespace vc::brokers::common
