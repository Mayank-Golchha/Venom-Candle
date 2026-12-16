#include "venom/scanner/fundamentals.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace vc::scanner {
namespace {

constexpr TimestampNs kDayNs = 86'400'000'000'000LL;

std::string normalize(std::string_view metric)
{
    std::string out(metric);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool usable(const FundamentalValue& value, TimestampNs asOf)
{
    if (!value.valid || !std::isfinite(value.value)) return false;
    if (asOf == kNoTimestamp) return true;
    return value.availabilityTimestamp != kNoTimestamp && value.availabilityTimestamp <= asOf;
}

double ratio(double numerator, double denominator, double scale = 1.0)
{
    if (!std::isfinite(numerator) || !std::isfinite(denominator) || denominator == 0.0) return kNaN;
    return numerator / denominator * scale;
}

struct Lookup {
    const FundamentalStore& store;
    InstrumentId id;
    TimestampNs asOf;
    double price;

    [[nodiscard]] Value raw(std::string_view metric) const
    {
        const FundamentalValue* value = store.latest(id, metric, asOf);
        if (!value || !usable(*value, asOf)) return Value::missing();
        return Value::of(value->value);
    }

    [[nodiscard]] Value compute(std::string_view metric, int depth = 0) const;
};

double growthValue(const Lookup& lookup, std::string_view metric, int minDaysBack = 300)
{
    const FundamentalValue* latest = lookup.store.latest(lookup.id, metric, lookup.asOf);
    if (!latest || !usable(*latest, lookup.asOf)) return kNaN;
    const FundamentalValue* previous = lookup.store.previous(lookup.id, metric, lookup.asOf, minDaysBack);
    if (!previous || !usable(*previous, lookup.asOf) || previous->value == 0.0) return kNaN;
    return (latest->value / previous->value - 1.0) * 100.0;
}

double cagr(const Lookup& lookup, std::string_view metric, int years)
{
    if (years <= 0) return kNaN;
    const auto series = lookup.store.series(lookup.id, metric);
    if (series.empty()) return kNaN;
    const FundamentalValue* latest = nullptr;
    for (const auto& value : series) {
        if (!usable(value, lookup.asOf)) continue;
        if (!latest || value.periodEnd > latest->periodEnd) latest = &value;
    }
    if (!latest || latest->periodEnd == kNoTimestamp) return kNaN;
    const TimestampNs cutoff = latest->periodEnd - static_cast<TimestampNs>(years) * 365 * kDayNs;
    const FundamentalValue* oldest = nullptr;
    for (const auto& value : series) {
        if (!usable(value, lookup.asOf)) continue;
        if (value.periodEnd == kNoTimestamp || value.periodEnd > cutoff) continue;
        if (!oldest || value.periodEnd > oldest->periodEnd) oldest = &value;
    }
    if (!oldest || oldest->value <= 0.0 || latest->value <= 0.0) return kNaN;
    return (std::pow(latest->value / oldest->value, 1.0 / static_cast<double>(years)) - 1.0) * 100.0;
}

Value Lookup::compute(std::string_view metric, int depth) const
{
    if (depth > 16) return Value::missing();
    const std::string name = normalize(metric);

    // Directly supplied values always win. Derived formulas only fill gaps.
    if (Value direct = raw(name); direct.valid) return direct;

    auto get = [&](std::string_view key) { return compute(key, depth + 1); };
    auto rawOr = [&](std::string_view key) { return raw(key); };
    auto n = [&](std::string_view key) { return get(key).number; };
    auto has = [&](std::string_view key) { return get(key).valid; };
    auto div = [&](std::string_view numerator, std::string_view denominator, double scale = 1.0) {
        Value a = get(numerator);
        Value b = get(denominator);
        if (!a.valid || !b.valid) return Value::missing();
        const double value = ratio(a.number, b.number, scale);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    };

    if (name == "pe" || name == "trailing_pe" || name == "price_to_earnings") {
        if (Value v = raw("trailing_pe"); v.valid) return v;
        if (Value v = raw("pe"); v.valid) return v;
        return div("market_cap", "net_income");
    }
    if (name == "forward_pe") return raw("forward_pe");
    if (name == "pb" || name == "price_to_book") return div("market_cap", "total_equity");
    if (name == "ps" || name == "price_to_sales") return div("market_cap", "revenue");
    if (name == "pcf" || name == "price_to_cash_flow") return div("market_cap", "operating_cash_flow");
    if (name == "pfcf" || name == "price_to_free_cash_flow") return div("market_cap", "free_cash_flow");
    if (name == "enterprise_value" || name == "ev") {
        if (Value v = raw("enterprise_value"); v.valid) return v;
        Value mcap = get("market_cap");
        Value debt = get("total_debt");
        Value cash = get("cash_and_equivalents");
        if (!mcap.valid) return Value::missing();
        return Value::of(mcap.number + (debt.valid ? debt.number : 0.0) - (cash.valid ? cash.number : 0.0));
    }
    if (name == "ev_ebitda") return div("enterprise_value", "ebitda");
    if (name == "ev_ebit") return div("enterprise_value", "ebit");
    if (name == "ev_sales") return div("enterprise_value", "revenue");
    if (name == "peg") return div("pe", "earnings_growth");
    if (name == "earnings_yield") {
        if (Value v = raw("earnings_yield"); v.valid) return v;
        Value pe = get("pe");
        if (pe.valid && pe.number != 0.0) return Value::of(100.0 / pe.number);
        return div("net_income", "market_cap", 100.0);
    }
    if (name == "fcf_yield") return div("free_cash_flow", "market_cap", 100.0);
    if (name == "dividend_yield") {
        if (Value v = raw("dividend_yield"); v.valid) return v;
        Value dps = get("dps");
        if (dps.valid && std::isfinite(price) && price > 0.0) return Value::of(dps.number / price * 100.0);
        return Value::missing();
    }
    if (name == "book_value_per_share") {
        if (Value v = raw("book_value_per_share"); v.valid) return v;
        return div("total_equity", "shares_outstanding");
    }
    if (name == "gross_margin") return div("gross_profit", "revenue", 100.0);
    if (name == "operating_margin") return div("operating_profit", "revenue", 100.0);
    if (name == "ebitda") {
        if (Value v = raw("ebitda"); v.valid) return v;
        Value ebit = get("ebit");
        Value da = get("depreciation_amortization");
        if (!ebit.valid) return Value::missing();
        return Value::of(ebit.number + (da.valid ? da.number : 0.0));
    }
    if (name == "ebitda_margin") return div("ebitda", "revenue", 100.0);
    if (name == "net_profit_margin") return div("net_income", "revenue", 100.0);
    if (name == "roe" || name == "return_on_equity") return div("net_income", "total_equity", 100.0);
    if (name == "roa" || name == "return_on_assets") return div("net_income", "total_assets", 100.0);
    if (name == "roic" || name == "return_on_invested_capital") {
        Value nopat = get("nopat");
        if (!nopat.valid) {
            Value ebit = get("ebit");
            Value tax = get("tax_rate");
            if (!ebit.valid) return Value::missing();
            nopat = Value::of(ebit.number * (1.0 - (tax.valid ? tax.number / 100.0 : 0.25)));
        }
        Value debt = get("total_debt");
        Value equity = get("total_equity");
        Value cash = get("cash_and_equivalents");
        if (!equity.valid) return Value::missing();
        const double invested = equity.number + (debt.valid ? debt.number : 0.0) -
                                (cash.valid ? cash.number : 0.0);
        return std::isfinite(ratio(nopat.number, invested, 100.0))
                   ? Value::of(ratio(nopat.number, invested, 100.0))
                   : Value::missing();
    }
    if (name == "roce" || name == "return_on_capital_employed") {
        Value ebit = get("ebit");
        Value assets = get("total_assets");
        Value liabilities = get("current_liabilities");
        if (!ebit.valid || !assets.valid) return Value::missing();
        const double capital = assets.number - (liabilities.valid ? liabilities.number : 0.0);
        return std::isfinite(ratio(ebit.number, capital, 100.0))
                   ? Value::of(ratio(ebit.number, capital, 100.0))
                   : Value::missing();
    }
    if (name == "asset_turnover") return div("revenue", "total_assets");
    if (name == "eps") {
        if (Value v = raw("eps"); v.valid) return v;
        return div("net_income", "shares_outstanding");
    }
    if (name == "diluted_eps") return raw("diluted_eps");
    if (name == "basic_eps") return raw("basic_eps");
    if (name == "revenue_growth" || name == "annual_revenue_growth") {
        const double value = growthValue(*this, "revenue", 300);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "quarterly_revenue_growth") {
        if (Value v = raw("quarterly_revenue_growth"); v.valid) return v;
        const double value = growthValue(*this, "revenue", 60);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "revenue_cagr_3y") {
        const double value = cagr(*this, "revenue", 3);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "revenue_cagr_5y") {
        const double value = cagr(*this, "revenue", 5);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "earnings_growth") {
        const double value = growthValue(*this, "net_income", 300);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "eps_growth") {
        const double value = growthValue(*this, "eps", 300);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "ebitda_growth") {
        const double value = growthValue(*this, "ebitda", 300);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "operating_profit_growth") {
        const double value = growthValue(*this, "operating_profit", 300);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "fcf_growth") {
        const double value = growthValue(*this, "free_cash_flow", 300);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "book_value_growth") {
        const double value = growthValue(*this, "total_equity", 300);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "dividend_growth") {
        const double value = growthValue(*this, "dps", 300);
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    }
    if (name == "total_debt") {
        if (Value v = raw("total_debt"); v.valid) return v;
        Value shortTerm = get("short_term_debt");
        Value longTerm = get("long_term_debt");
        if (!shortTerm.valid && !longTerm.valid) return Value::missing();
        return Value::of((shortTerm.valid ? shortTerm.number : 0.0) +
                         (longTerm.valid ? longTerm.number : 0.0));
    }
    if (name == "net_debt") {
        if (Value v = raw("net_debt"); v.valid) return v;
        Value debt = get("total_debt");
        Value cash = get("cash_and_equivalents");
        if (!debt.valid) return Value::missing();
        return Value::of(debt.number - (cash.valid ? cash.number : 0.0));
    }
    if (name == "debt_to_equity") return div("total_debt", "total_equity");
    if (name == "debt_to_assets") return div("total_debt", "total_assets");
    if (name == "net_debt_ebitda") return div("net_debt", "ebitda");
    if (name == "interest_coverage") return div("ebit", "interest_expense");
    if (name == "current_ratio") return div("current_assets", "current_liabilities");
    if (name == "quick_ratio") {
        Value assets = get("current_assets");
        Value inventory = get("inventory");
        Value liabilities = get("current_liabilities");
        if (!assets.valid || !liabilities.valid) return Value::missing();
        const double quick = assets.number - (inventory.valid ? inventory.number : 0.0);
        return std::isfinite(ratio(quick, liabilities.number))
                   ? Value::of(ratio(quick, liabilities.number))
                   : Value::missing();
    }
    if (name == "cash_ratio") return div("cash_and_equivalents", "current_liabilities");
    if (name == "working_capital") {
        Value assets = get("current_assets");
        Value liabilities = get("current_liabilities");
        if (!assets.valid || !liabilities.valid) return Value::missing();
        return Value::of(assets.number - liabilities.number);
    }
    if (name == "free_cash_flow") {
        if (Value v = raw("free_cash_flow"); v.valid) return v;
        Value ocf = get("operating_cash_flow");
        Value capex = get("capex");
        if (!ocf.valid) return Value::missing();
        return Value::of(ocf.number - (capex.valid ? capex.number : 0.0));
    }
    if (name == "cash_conversion" || name == "cash_flow_to_net_income") {
        return div("operating_cash_flow", "net_income", 100.0);
    }
    if (name == "capex_to_revenue") return div("capex", "revenue", 100.0);
    if (name == "ocf_per_share") return div("operating_cash_flow", "shares_outstanding");
    if (name == "fcf_per_share") return div("free_cash_flow", "shares_outstanding");
    if (name == "payout_ratio") {
        if (Value v = raw("payout_ratio"); v.valid) return v;
        return div("dps", "eps", 100.0);
    }
    if (name == "dividend_coverage_eps") return div("eps", "dps");
    if (name == "dividend_coverage_fcf") return div("fcf_per_share", "dps");
    if (name == "altman_z") {
        Value wc = get("working_capital");
        Value ta = get("total_assets");
        Value re = get("retained_earnings");
        Value ebit = get("ebit");
        Value mcap = get("market_cap");
        Value tl = get("total_liabilities");
        Value sales = get("revenue");
        if (!ta.valid || ta.number == 0.0) return Value::missing();
        double z = 0.0;
        if (wc.valid) z += 1.2 * wc.number / ta.number;
        if (re.valid) z += 1.4 * re.number / ta.number;
        if (ebit.valid) z += 3.3 * ebit.number / ta.number;
        if (mcap.valid && tl.valid && tl.number != 0.0) z += 0.6 * mcap.number / tl.number;
        if (sales.valid) z += 1.0 * sales.number / ta.number;
        return Value::of(z);
    }
    if (name == "earnings_surprise") {
        Value actual = get("eps_actual");
        Value estimate = get("eps_estimate");
        if (!actual.valid || !estimate.valid || estimate.number == 0.0) return Value::missing();
        return Value::of((actual.number - estimate.number) / std::abs(estimate.number) * 100.0);
    }
    if (name == "consensus_eps") {
        if (Value v = raw("consensus_eps"); v.valid) return v;
        return raw("eps_estimate");
    }
    if (name == "consensus_revenue") {
        if (Value v = raw("consensus_revenue"); v.valid) return v;
        return raw("revenue_estimate");
    }
    if (name == "dilution") {
        if (Value v = raw("dilution"); v.valid) return v;
        return Value::missing();
    }

    (void)rawOr;
    (void)n;
    (void)has;
    return Value::missing();
}

const std::unordered_set<std::string>& metricSet()
{
    static const std::unordered_set<std::string> metrics = {
        "market_cap", "enterprise_value", "ev", "pe", "trailing_pe", "price_to_earnings",
        "forward_pe", "pb", "price_to_book", "ps", "price_to_sales", "pcf",
        "price_to_cash_flow", "pfcf", "price_to_free_cash_flow", "ev_ebitda", "ev_ebit",
        "ev_sales", "peg", "earnings_yield", "fcf_yield", "dividend_yield",
        "book_value_per_share", "intrinsic_value", "revenue", "gross_profit", "gross_margin",
        "operating_profit", "operating_margin", "ebit", "ebitda", "ebitda_margin",
        "net_income", "net_profit_margin", "roe", "return_on_equity", "roa",
        "return_on_assets", "roic", "return_on_invested_capital", "roce",
        "return_on_capital_employed", "asset_turnover", "eps", "diluted_eps", "basic_eps",
        "revenue_growth", "quarterly_revenue_growth", "annual_revenue_growth",
        "revenue_cagr_3y", "revenue_cagr_5y", "earnings_growth", "eps_growth",
        "ebitda_growth", "operating_profit_growth", "fcf_growth", "book_value_growth",
        "dividend_growth", "total_assets", "total_liabilities", "total_equity",
        "total_debt", "net_debt", "debt_to_equity", "debt_to_assets", "net_debt_ebitda",
        "interest_coverage", "current_ratio", "quick_ratio", "cash_ratio", "working_capital",
        "operating_cash_flow", "free_cash_flow", "capex", "cash_and_equivalents",
        "altman_z", "investing_cash_flow", "financing_cash_flow", "cash_conversion",
        "cash_flow_to_net_income", "capex_to_revenue", "ocf_per_share", "fcf_per_share",
        "dps", "payout_ratio", "dividend_coverage_eps", "dividend_coverage_fcf",
        "promoter_ownership", "institutional_ownership", "fii_ownership", "insider_ownership",
        "pledged_shares", "shares_outstanding", "free_float", "dilution",
        "analyst_eps_estimate", "revenue_estimate", "earnings_surprise", "consensus_eps",
        "consensus_revenue", "eps_actual", "eps_estimate", "current_assets",
        "current_liabilities", "inventory", "interest_expense", "retained_earnings",
        "depreciation_amortization", "short_term_debt", "long_term_debt", "tax_rate",
        "nopat", "dividend_per_share", "ex_dividend_date", "payment_date"
    };
    return metrics;
}

} // namespace

void FundamentalStore::add(InstrumentId id, FundamentalValue value)
{
    if (id == kInvalidInstrument) return;
    if (m_data.size() <= id) m_data.resize(static_cast<std::size_t>(id) + 1);
    value.metric = normalize(value.metric);
    auto& series = m_data[id][value.metric];
    series.push_back(std::move(value));
    std::stable_sort(series.begin(), series.end(), [](const FundamentalValue& a, const FundamentalValue& b) {
        if (a.availabilityTimestamp != b.availabilityTimestamp) {
            return a.availabilityTimestamp < b.availabilityTimestamp;
        }
        return a.periodEnd < b.periodEnd;
    });
}

void FundamentalStore::add(InstrumentId id, std::span<const FundamentalValue> values)
{
    for (const auto& value : values) add(id, value);
}

void FundamentalStore::resize(std::size_t count)
{
    m_data.resize(count);
}

const FundamentalValue* FundamentalStore::latest(InstrumentId id, std::string_view metric,
                                                 TimestampNs asOf) const
{
    if (id >= m_data.size()) return nullptr;
    const auto& map = m_data[id];
    auto it = map.find(normalize(metric));
    if (it == map.end()) return nullptr;
    const FundamentalValue* best = nullptr;
    for (const auto& value : it->second) {
        if (!usable(value, asOf)) continue;
        if (!best || value.periodEnd > best->periodEnd ||
            (value.periodEnd == best->periodEnd &&
             value.availabilityTimestamp > best->availabilityTimestamp)) {
            best = &value;
        }
    }
    return best;
}

std::span<const FundamentalValue> FundamentalStore::series(InstrumentId id,
                                                           std::string_view metric) const
{
    if (id >= m_data.size()) return {};
    const auto& map = m_data[id];
    auto it = map.find(normalize(metric));
    return it == map.end() ? std::span<const FundamentalValue>{} : std::span<const FundamentalValue>(it->second);
}

const FundamentalValue* FundamentalStore::previous(InstrumentId id, std::string_view metric,
                                                   TimestampNs asOf, int minDaysBack) const
{
    if (id >= m_data.size() || minDaysBack < 0) return nullptr;
    const auto& map = m_data[id];
    auto it = map.find(normalize(metric));
    if (it == map.end()) return nullptr;
    const FundamentalValue* latestValue = latest(id, metric, asOf);
    if (!latestValue) return nullptr;
    const TimestampNs cutoff = latestValue->periodEnd - static_cast<TimestampNs>(minDaysBack) * kDayNs;
    const FundamentalValue* best = nullptr;
    for (const auto& value : it->second) {
        if (!usable(value, asOf)) continue;
        if (value.periodEnd == kNoTimestamp || value.periodEnd > cutoff) continue;
        if (!best || value.periodEnd > best->periodEnd) best = &value;
    }
    return best;
}

bool FundamentalStore::hasMetric(InstrumentId id, std::string_view metric) const
{
    return latest(id, metric) != nullptr;
}

std::vector<std::string> FundamentalStore::metrics(InstrumentId id) const
{
    std::vector<std::string> out;
    if (id >= m_data.size()) return out;
    out.reserve(m_data[id].size());
    for (const auto& [name, values] : m_data[id]) {
        if (!values.empty()) out.push_back(name);
    }
    return out;
}

Value FundamentalEngine::value(const FundamentalStore& store, InstrumentId id,
                               std::string_view metric, TimestampNs asOf, double price)
{
    Lookup lookup{store, id, asOf, price};
    return lookup.compute(metric, 0);
}

bool FundamentalEngine::isKnownMetric(std::string_view metric)
{
    return metricSet().find(normalize(metric)) != metricSet().end();
}

std::vector<std::string_view> FundamentalEngine::knownMetrics()
{
    std::vector<std::string_view> out;
    out.reserve(metricSet().size());
    for (const auto& name : metricSet()) out.push_back(name);
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace vc::scanner
