#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "pine/ast.hpp"
#include "pine/compiler.hpp"
#include "pine/engine.hpp"
#include "pine/time.hpp"
#include "pine/value.hpp"

namespace {

struct Options {
    std::string scriptPath;
    std::string csvPath;
    std::string symbol = "TEST";
    std::string timeframe = "60";
    int bars = 100;
    bool dumpAst = false;
    bool printPlots = false;
    bool printDrawings = false;
    bool printGlobals = true;
    bool quiet = false;
    bool help = false;
    std::vector<std::pair<std::string, pine::Value>> inputs;
};

void printUsage(std::ostream& out) {
    out << "Usage: pine-run [options] <script.pine>\n"
           "\n"
           "Options:\n"
           "  --bars N            Number of synthetic bars to generate (default 100)\n"
           "  --csv PATH          Load OHLCV bars from a CSV file\n"
           "  --symbol SYM        Set syminfo.ticker (default TEST)\n"
           "  --timeframe TF      Set timeframe.period (default 60)\n"
           "  --input KEY=VALUE   Override an input.* value\n"
           "  --dump              Dump the parsed AST\n"
           "  --plots             Print plot records\n"
           "  --drawings          Print drawing objects\n"
           "  --no-globals        Do not print final global variables\n"
           "  --quiet             Only print diagnostics\n"
           "  -h, --help          Show this help\n";
}

bool parseDouble(const std::string& text, double& out) {
    if (text.empty()) return false;
    try {
        std::size_t consumed = 0;
        double value = std::stod(text, &consumed);
        if (consumed != text.size()) return false;
        out = value;
        return true;
    } catch (...) {
        return false;
    }
}

pine::Value parseInputValue(const std::string& text) {
    if (text == "true") return pine::Value::boolean(true);
    if (text == "false") return pine::Value::boolean(false);
    double number = 0.0;
    if (parseDouble(text, number)) return pine::Value::number(number);
    if (!text.empty() && text.front() == '#') return pine::Value::color(text);
    return pine::Value::string(text);
}

bool parseArgs(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next = [&](const char* what) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "error: " << what << " expects a value\n";
                std::exit(2);
            }
            return argv[++i];
        };

        if (arg == "-h" || arg == "--help") {
            options.help = true;
        } else if (arg == "--bars") {
            options.bars = std::max(1, std::atoi(next("--bars").c_str()));
        } else if (arg == "--csv") {
            options.csvPath = next("--csv");
        } else if (arg == "--symbol") {
            options.symbol = next("--symbol");
        } else if (arg == "--timeframe") {
            options.timeframe = next("--timeframe");
        } else if (arg == "--input") {
            std::string pair = next("--input");
            auto eq = pair.find('=');
            if (eq == std::string::npos || eq == 0) {
                std::cerr << "error: --input expects KEY=VALUE\n";
                return false;
            }
            options.inputs.emplace_back(pair.substr(0, eq), parseInputValue(pair.substr(eq + 1)));
        } else if (arg == "--dump") {
            options.dumpAst = true;
        } else if (arg == "--plots") {
            options.printPlots = true;
        } else if (arg == "--drawings") {
            options.printDrawings = true;
        } else if (arg == "--no-globals") {
            options.printGlobals = false;
        } else if (arg == "--quiet") {
            options.quiet = true;
        } else if (!arg.empty() && arg.front() == '-') {
            std::cerr << "error: unknown option '" << arg << "'\n";
            return false;
        } else if (options.scriptPath.empty()) {
            options.scriptPath = arg;
        } else {
            std::cerr << "error: unexpected argument '" << arg << "'\n";
            return false;
        }
    }
    return true;
}

std::string trim(const std::string& text) {
    auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    auto end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}

std::vector<std::string> splitCsv(const std::string& line) {
    std::vector<std::string> fields;
    std::string current;
    bool quoted = false;
    for (char c : line) {
        if (c == '"') {
            quoted = !quoted;
        } else if (c == ',' && !quoted) {
            fields.push_back(trim(current));
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    fields.push_back(trim(current));
    return fields;
}

bool looksNumeric(const std::string& text) {
    double ignored = 0.0;
    return parseDouble(text, ignored);
}

std::int64_t parseTimestamp(const std::string& text) {
    if (looksNumeric(text)) return static_cast<std::int64_t>(std::stod(text));

    std::tm tm{};
    std::istringstream in(text);
    if (text.find('T') != std::string::npos) {
        in >> std::get_time(&tm, "%Y-%m-%dT%H:%M:%S");
        if (in.fail()) {
            in.clear();
            in.str(text);
            in >> std::get_time(&tm, "%Y-%m-%dT%H:%M");
        }
    } else if (text.find(':') != std::string::npos) {
        in >> std::get_time(&tm, "%Y-%m-%d %H:%M:%S");
        if (in.fail()) {
            in.clear();
            in.str(text);
            in >> std::get_time(&tm, "%Y-%m-%d %H:%M");
        }
    } else {
        in >> std::get_time(&tm, "%Y-%m-%d");
    }
    if (in.fail()) return 0;
    return pine::utcEpochSeconds(tm.tm_year + 1900, static_cast<unsigned>(tm.tm_mon + 1),
                                 static_cast<unsigned>(tm.tm_mday), tm.tm_hour, tm.tm_min,
                                 tm.tm_sec);
}

std::vector<pine::Bar> loadCsv(const std::string& path, bool& ok) {
    std::vector<pine::Bar> bars;
    std::ifstream in(path);
    if (!in) {
        std::cerr << "error: cannot open '" << path << "'\n";
        ok = false;
        return bars;
    }

    std::string line;
    bool first = true;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line.front() == '#') continue;
        auto fields = splitCsv(line);
        if (first) {
            first = false;
            std::string joined;
            for (const auto& f : fields) joined += f;
            std::string lower;
            std::transform(joined.begin(), joined.end(), std::back_inserter(lower),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower.find("open") != std::string::npos &&
                lower.find("close") != std::string::npos) {
                continue;
            }
        }
        if (fields.size() < 5) {
            std::cerr << "error: CSV rows need at least open,high,low,close,volume\n";
            ok = false;
            return {};
        }

        pine::Bar bar;
        std::size_t offset = 0;
        if (!looksNumeric(fields[0]) || fields.size() >= 6) {
            bar.time = parseTimestamp(fields[0]);
            offset = 1;
        }
        if (fields.size() < offset + 5) {
            std::cerr << "error: CSV row has too few numeric columns\n";
            ok = false;
            return {};
        }
        double values[5] = {0, 0, 0, 0, 0};
        for (int c = 0; c < 5; ++c) {
            if (!parseDouble(fields[offset + static_cast<std::size_t>(c)], values[c])) {
                std::cerr << "error: invalid number in CSV row: '" << line << "'\n";
                ok = false;
                return {};
            }
        }
        bar.open = values[0];
        bar.high = values[1];
        bar.low = values[2];
        bar.close = values[3];
        bar.volume = values[4];
        bars.push_back(bar);
    }

    if (bars.empty()) {
        std::cerr << "error: no bars loaded from '" << path << "'\n";
        ok = false;
    }
    ok = true;
    return bars;
}

std::vector<pine::Bar> syntheticBars(int count) {
    std::vector<pine::Bar> bars;
    bars.reserve(static_cast<std::size_t>(count));
    double price = 100.0;
    for (int i = 0; i < count; ++i) {
        pine::Bar bar;
        bar.open = price;
        double drift = std::sin(static_cast<double>(i) * 0.15) * 1.2 + 0.05;
        bar.close = price + drift;
        bar.high = std::max(bar.open, bar.close) + 0.6;
        bar.low = std::min(bar.open, bar.close) - 0.6;
        bar.volume = 1000.0 + static_cast<double>((i * 37) % 500);
        bar.time = 1577836800 + static_cast<std::int64_t>(i) * 3600;
        bars.push_back(bar);
        price = bar.close;
    }
    return bars;
}

std::string formatBarTime(std::int64_t epoch) {
    const pine::UtcDateTime tm = pine::utcDateTime(epoch);
    std::ostringstream out;
    out << std::setfill('0') << std::setw(4) << tm.year << '-'
        << std::setw(2) << tm.month << '-' << std::setw(2) << tm.day << ' '
        << std::setw(2) << tm.hour << ':' << std::setw(2) << tm.minute;
    return out.str();
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    if (!parseArgs(argc, argv, options)) {
        printUsage(std::cerr);
        return 2;
    }
    if (options.help) {
        printUsage(std::cout);
        return 0;
    }
    if (options.scriptPath.empty()) {
        std::cerr << "error: no script specified\n";
        printUsage(std::cerr);
        return 2;
    }

    std::ifstream in(options.scriptPath);
    if (!in) {
        std::cerr << "error: cannot open '" << options.scriptPath << "'\n";
        return 2;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    std::string source = buffer.str();

    pine::CompileResult compiled = pine::compile(source, options.scriptPath);
    if (!compiled.diagnostics.empty()) compiled.diagnostics.print(std::cerr);
    if (!compiled.ok()) {
        std::cerr << "compilation failed\n";
        return 2;
    }

    if (options.dumpAst) std::cout << pine::dump(*compiled.program) << '\n';

    bool csvOk = true;
    std::vector<pine::Bar> bars =
        options.csvPath.empty() ? syntheticBars(options.bars) : loadCsv(options.csvPath, csvOk);
    if (!csvOk) {
        std::cerr << "failed to load bars\n";
        return 2;
    }

    pine::EngineOptions engineOptions;
    engineOptions.symbol = options.symbol;
    engineOptions.timeframe = options.timeframe;
    for (const auto& [key, value] : options.inputs) engineOptions.inputs[key] = value;

    pine::Engine engine(compiled.program, engineOptions);
    engine.run(bars);

    if (!engine.diagnostics().empty()) engine.diagnostics().print(std::cerr);

    if (!options.quiet) {
        std::cout << "symbol:    " << options.symbol << '\n';
        std::cout << "timeframe: " << options.timeframe << '\n';
        std::cout << "bars:      " << engine.bars().size() << '\n';
        if (!engine.bars().empty()) {
            std::cout << "range:     " << formatBarTime(engine.bars().front().time) << " .. "
                      << formatBarTime(engine.bars().back().time) << '\n';
        }
        std::cout << "plots:     " << engine.plots().size() << '\n';
        std::cout << "alerts:    " << engine.alerts().size() << '\n';
        std::cout << "drawings:  "
                  << engine.labels().size() + engine.lines().size() + engine.boxes().size() +
                         engine.tables().size() + engine.linefills().size()
                  << '\n';

        if (options.printGlobals && !engine.globalNames().empty()) {
            std::cout << "\nfinal globals:\n";
            for (const auto& name : engine.globalNames()) {
                const pine::Value value = engine.getGlobal(name);
                std::cout << "  " << std::left << std::setw(20) << name << " = "
                          << value.toString() << "  (" << value.typeName() << ")\n";
            }
        }

        if (options.printPlots && !engine.plots().empty()) {
            std::cout << "\nlast plots:\n";
            const std::size_t limit = 12;
            const std::size_t begin =
                engine.plots().size() > limit ? engine.plots().size() - limit : 0;
            for (std::size_t i = begin; i < engine.plots().size(); ++i) {
                const pine::PlotRecord& record = engine.plots()[i];
                std::cout << "  bar " << record.barIndex << ' ' << record.kind;
                if (!record.title.empty()) std::cout << " \"" << record.title << '"';
                std::cout << " = " << record.value.toString();
                if (!record.color.isNa()) std::cout << " color=" << record.color.toString();
                std::cout << '\n';
            }
        }

        if (!engine.alerts().empty() && engine.alerts().size() <= 8) {
            std::cout << "\nalerts:\n";
            for (const auto& alert : engine.alerts()) {
                std::cout << "  bar " << alert.barIndex << ": " << alert.message << " ["
                          << alert.frequency << "]\n";
            }
        }

        if (options.printDrawings) {
            const char* kinds[] = {"label", "line", "box", "table", "linefill"};
            for (const char* kind : kinds) {
                const auto& objects = engine.drawingObjects(kind);
                for (const auto& object : objects) {
                    if (!object) continue;
                    std::cout << "  " << kind << " " << object->typeName << "(";
                    bool first = true;
                    for (const auto& [name, value] : object->fields) {
                        if (!first) std::cout << ", ";
                        first = false;
                        std::cout << name << '=' << value.toString();
                    }
                    std::cout << ")\n";
                }
            }
        }
    }

    return engine.hasErrors() ? 1 : 0;
}
