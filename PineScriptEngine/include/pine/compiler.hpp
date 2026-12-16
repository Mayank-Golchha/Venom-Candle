#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "pine/ast.hpp"
#include "pine/diagnostics.hpp"

namespace pine {

struct CompileOptions {
    bool validate = true;
    bool allowMissingVersion = true;
};

struct CompileResult {
    std::shared_ptr<Program> program;
    DiagnosticBag diagnostics;
    int version = 0;
    std::string strategyAlertMessage;

    [[nodiscard]] bool ok() const { return program != nullptr && !diagnostics.hasErrors(); }
};

// Front end entry point: lexes, parses and validates a Pine Script program.
class Compiler {
public:
    CompileResult compile(std::string_view source, std::string filename = "<script>",
                          CompileOptions options = {}) const;
};

[[nodiscard]] CompileResult compile(std::string_view source, std::string filename = "<script>",
                                    CompileOptions options = {});

}  // namespace pine
