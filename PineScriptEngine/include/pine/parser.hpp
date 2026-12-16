#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "pine/ast.hpp"
#include "pine/diagnostics.hpp"
#include "pine/token.hpp"

namespace pine {

struct ParseResult {
    std::shared_ptr<Program> program;
    DiagnosticBag diagnostics;
    int version = 0;
    std::string strategyAlertMessage;

    [[nodiscard]] bool ok() const { return program != nullptr && !diagnostics.hasErrors(); }
};

class Parser {
public:
    ParseResult parse(std::string_view source, std::string filename = "<script>") const;
    ParseResult parseTokens(std::vector<Token> tokens, std::string filename = "<script>",
                            int version = 0, std::string strategyAlertMessage = {}) const;
};

}  // namespace pine
