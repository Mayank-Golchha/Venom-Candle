#pragma once

#include "venom/scanner/config.h"
#include "venom/scanner/events.h"
#include "venom/scanner/result.h"
#include "venom/scanner/scanner.h"

#include <string>
#include <string_view>

namespace vc::scanner {

[[nodiscard]] std::string toJson(const ScannerResult& result);
[[nodiscard]] std::string toJson(const ScannerDefinition& definition);
[[nodiscard]] std::string toJson(const ScannerConfig& config);
[[nodiscard]] std::string toJson(const std::vector<ScannerEvent>& events);

[[nodiscard]] Result<ScannerDefinition> scannerDefinitionFromJson(
    std::string_view json,
    const ScannerConfig& config = ScannerConfig{},
    const IndicatorEngine* indicators = nullptr);

} // namespace vc::scanner
