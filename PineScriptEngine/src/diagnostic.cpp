#include "pine/diagnostics.hpp"

#include <sstream>

namespace pine {

std::string Diagnostic::toString() const {
    std::ostringstream out;
    if (!filename.empty()) out << filename;
    if (loc.valid()) {
        if (!filename.empty()) out << ':';
        out << loc.line << ':' << loc.column;
    }
    if (!filename.empty() || loc.valid()) out << ": ";
    out << severityName(severity) << ": " << message;
    return out.str();
}

void DiagnosticBag::error(std::string message, SourceLoc loc, std::string filename) {
    diagnostics_.push_back({Severity::Error, std::move(message), loc, std::move(filename)});
    ++errorCount_;
}

void DiagnosticBag::warning(std::string message, SourceLoc loc, std::string filename) {
    diagnostics_.push_back({Severity::Warning, std::move(message), loc, std::move(filename)});
    ++warningCount_;
}

void DiagnosticBag::note(std::string message, SourceLoc loc, std::string filename) {
    diagnostics_.push_back({Severity::Note, std::move(message), loc, std::move(filename)});
}

std::vector<Diagnostic> DiagnosticBag::errors() const {
    std::vector<Diagnostic> out;
    out.reserve(errorCount_);
    for (const auto& d : diagnostics_) {
        if (d.severity == Severity::Error) out.push_back(d);
    }
    return out;
}

void DiagnosticBag::clear() {
    diagnostics_.clear();
    errorCount_ = 0;
    warningCount_ = 0;
}

void DiagnosticBag::append(const DiagnosticBag& other) {
    for (const auto& d : other.diagnostics_) {
        diagnostics_.push_back(d);
        if (d.severity == Severity::Error) ++errorCount_;
        if (d.severity == Severity::Warning) ++warningCount_;
    }
}

void DiagnosticBag::print(std::ostream& out) const {
    for (const auto& d : diagnostics_) out << d.toString() << '\n';
}

}  // namespace pine
