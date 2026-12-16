#pragma once

#include <cstddef>
#include <ostream>
#include <string>
#include <vector>

namespace pine {

struct SourceLoc {
    int line = 1;
    int column = 1;
    std::size_t offset = 0;

    [[nodiscard]] bool valid() const { return line > 0; }
};

enum class Severity { Error, Warning, Note };

[[nodiscard]] inline const char* severityName(Severity s) {
    switch (s) {
        case Severity::Error: return "error";
        case Severity::Warning: return "warning";
        case Severity::Note: return "note";
    }
    return "note";
}

struct Diagnostic {
    Severity severity = Severity::Error;
    std::string message;
    SourceLoc loc;
    std::string filename;

    [[nodiscard]] std::string toString() const;
};

class DiagnosticBag {
public:
    void error(std::string message, SourceLoc loc = {}, std::string filename = {});
    void warning(std::string message, SourceLoc loc = {}, std::string filename = {});
    void note(std::string message, SourceLoc loc = {}, std::string filename = {});

    [[nodiscard]] const std::vector<Diagnostic>& all() const { return diagnostics_; }
    [[nodiscard]] std::vector<Diagnostic> errors() const;
    [[nodiscard]] bool hasErrors() const { return errorCount_ > 0; }
    [[nodiscard]] std::size_t errorCount() const { return errorCount_; }
    [[nodiscard]] std::size_t warningCount() const { return warningCount_; }
    [[nodiscard]] bool empty() const { return diagnostics_.empty(); }
    void clear();

    void append(const DiagnosticBag& other);
    void print(std::ostream& out) const;

private:
    std::vector<Diagnostic> diagnostics_;
    std::size_t errorCount_ = 0;
    std::size_t warningCount_ = 0;
};

}  // namespace pine
