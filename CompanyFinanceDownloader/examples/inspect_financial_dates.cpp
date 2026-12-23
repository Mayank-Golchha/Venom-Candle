#include "stockdata/StockDataEngine.h"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <string>

namespace {
std::string nseSymbol(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const auto colon = value.rfind(':');
    if (colon != std::string::npos) value.erase(0, colon + 1);
    if (value.size() > 3 && value.compare(value.size() - 3, 3, "-EQ") == 0) value.resize(value.size() - 3);
    return value;
}
}

int main(int argc, char** argv)
{
    const std::string symbol = nseSymbol(argc > 1 ? argv[1] : "HDFCBANK");
    stockdata::StockDataEngine engine;
    const auto data = engine.fetchFinancials(symbol, 0);
    std::cout << "Symbol: " << symbol << '\n'
              << "Integrated: " << stockdata::toString(data.integratedMeta.status)
              << ", records=" << data.integratedMeta.recordCount
              << ", error=" << data.integratedMeta.error << '\n'
              << "Legacy: " << stockdata::toString(data.legacyMeta.status)
              << ", records=" << data.legacyMeta.recordCount
              << ", error=" << data.legacyMeta.error << '\n'
              << "Parsed filing rows: " << data.filings.size() << '\n';
    for (const auto& filing : data.filings) {
        std::cout << "source=" << filing.sourceKind
                  << " type=" << filing.resultType
                  << " period=" << filing.periodEnd
                  << " canonical=" << (filing.canonicalForPeriod ? "yes" : "no")
                  << " broadcast=[" << filing.broadcastAt << ']'
                  << " filed=[" << filing.filedAt << ']'
                  << " symbol=[" << filing.symbol << "]\n";
    }
}
