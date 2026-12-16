// condition.h — C++ numpy/pandas-style condition builder API for Venom Scanner.
//
// Use this header instead of writing any string expressions. Build filters and
// ranking expressions as ordinary C++ lambdas and method chains, exactly the
// way you would write vectorised logic in pandas/numpy:
//
//   using namespace vc::scanner;
//   using F = Field;
//
//   // --- numpy/pandas style: operate on a whole column of values ---
//   Series closes   = universe.col(F::Close);           // shape [N]
//   Series rsi14    = universe.indicator("rsi", {14});  // shape [N]
//   Mask   filtered = (closes > 1000) & (rsi14 < 30);  // element-wise
//   auto   result   = scanner.run(filtered, universe, store);
//
//   // --- lambda/functor style: per-instrument predicate ---
//   Condition above1000 = Cond::gt(F::Close, 1000.0);
//   Condition oversold  = Cond::lt(Ind::rsi(14), 30.0);
//   Condition combined  = above1000 & oversold;
//   auto result = scanner.run(combined, universe, store);
//
//   // --- builder style ---
//   auto def = ScannerBuilder{}
//                  .filter(Cond::gt(F::Close, 1000.0))
//                  .filter(Cond::lt(Ind::rsi(14), 30.0))
//                  .rank_by(RankExpr::field(F::ChangePct), false)
//                  .limit(10)
//                  .build();
//   auto result = scanner.run(def, universe, store);

#pragma once

#include "venom/scanner/indicators.h"
#include "venom/scanner/market_data.h"
#include "venom/scanner/result.h"
#include "venom/scanner/scanner.h"
#include "venom/scanner/types.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace vc::scanner {

// ─────────────────────────────────────────────────────────────────────────────
// Series — a dense column of doubles, one value per instrument in the universe.
// Mimics numpy ndarray vectorised arithmetic. All ops produce NaN where either
// operand is NaN (missing-value-safe by design).
// ─────────────────────────────────────────────────────────────────────────────

class Mask; // forward

class Series {
public:
    Series() = default;
    explicit Series(std::vector<double> values) : m_data(std::move(values)) {}
    explicit Series(std::size_t n, double fill = kNaN) : m_data(n, fill) {}

    [[nodiscard]] std::size_t size() const noexcept { return m_data.size(); }
    [[nodiscard]] bool empty() const noexcept { return m_data.empty(); }

    [[nodiscard]] double  operator[](std::size_t i) const noexcept { return m_data[i]; }
    [[nodiscard]] double& operator[](std::size_t i) noexcept       { return m_data[i]; }

    [[nodiscard]] const double* data() const noexcept { return m_data.data(); }
    [[nodiscard]] double*       data()       noexcept { return m_data.data(); }

    [[nodiscard]] std::vector<double>::const_iterator begin() const noexcept { return m_data.begin(); }
    [[nodiscard]] std::vector<double>::const_iterator end()   const noexcept { return m_data.end(); }

    // ── arithmetic ──────────────────────────────────────────────────────────

#define VC_SERIES_BINOP_SCALAR(op)                                             \
    [[nodiscard]] Series operator op(double rhs) const {                       \
        Series out(m_data.size());                                             \
        for (std::size_t i = 0; i < m_data.size(); ++i)                       \
            out[i] = std::isfinite(m_data[i]) ? m_data[i] op rhs : kNaN;      \
        return out;                                                            \
    }                                                                          \
    [[nodiscard]] friend Series operator op(double lhs, const Series& rhs) {  \
        Series out(rhs.m_data.size());                                         \
        for (std::size_t i = 0; i < rhs.m_data.size(); ++i)                   \
            out[i] = std::isfinite(rhs.m_data[i]) ? lhs op rhs.m_data[i] : kNaN; \
        return out;                                                            \
    }

#define VC_SERIES_BINOP_SERIES(op)                                             \
    [[nodiscard]] Series operator op(const Series& rhs) const {               \
        const std::size_t n = std::min(m_data.size(), rhs.m_data.size());     \
        Series out(n);                                                         \
        for (std::size_t i = 0; i < n; ++i)                                   \
            out[i] = (std::isfinite(m_data[i]) && std::isfinite(rhs[i]))      \
                     ? m_data[i] op rhs[i] : kNaN;                            \
        return out;                                                            \
    }

    VC_SERIES_BINOP_SCALAR(+)  VC_SERIES_BINOP_SERIES(+)
    VC_SERIES_BINOP_SCALAR(-)  VC_SERIES_BINOP_SERIES(-)
    VC_SERIES_BINOP_SCALAR(*)  VC_SERIES_BINOP_SERIES(*)

    [[nodiscard]] Series operator/(double rhs) const {
        if (rhs == 0.0) return Series(m_data.size(), kNaN);
        Series out(m_data.size());
        for (std::size_t i = 0; i < m_data.size(); ++i)
            out[i] = std::isfinite(m_data[i]) ? m_data[i] / rhs : kNaN;
        return out;
    }
    [[nodiscard]] friend Series operator/(double lhs, const Series& rhs) {
        Series out(rhs.m_data.size());
        for (std::size_t i = 0; i < rhs.m_data.size(); ++i)
            out[i] = (std::isfinite(rhs.m_data[i]) && rhs.m_data[i] != 0.0)
                     ? lhs / rhs.m_data[i] : kNaN;
        return out;
    }
    [[nodiscard]] Series operator/(const Series& rhs) const {
        const std::size_t n = std::min(m_data.size(), rhs.m_data.size());
        Series out(n);
        for (std::size_t i = 0; i < n; ++i)
            out[i] = (std::isfinite(m_data[i]) && std::isfinite(rhs[i]) && rhs[i] != 0.0)
                     ? m_data[i] / rhs[i] : kNaN;
        return out;
    }

    [[nodiscard]] Series operator-() const {
        Series out(m_data.size());
        for (std::size_t i = 0; i < m_data.size(); ++i)
            out[i] = std::isfinite(m_data[i]) ? -m_data[i] : kNaN;
        return out;
    }

    // numpy-style pow
    [[nodiscard]] Series pow(double exp) const {
        Series out(m_data.size());
        for (std::size_t i = 0; i < m_data.size(); ++i)
            out[i] = std::isfinite(m_data[i]) ? std::pow(m_data[i], exp) : kNaN;
        return out;
    }
    [[nodiscard]] Series pow(const Series& exp) const {
        const std::size_t n = std::min(m_data.size(), exp.m_data.size());
        Series out(n);
        for (std::size_t i = 0; i < n; ++i)
            out[i] = (std::isfinite(m_data[i]) && std::isfinite(exp[i]))
                     ? std::pow(m_data[i], exp[i]) : kNaN;
        return out;
    }
    [[nodiscard]] Series abs()   const { return apply([](double v){ return std::abs(v); }); }
    [[nodiscard]] Series sqrt()  const { return apply([](double v){ return std::sqrt(v); }); }
    [[nodiscard]] Series log()   const { return apply([](double v){ return std::log(v); }); }
    [[nodiscard]] Series log10() const { return apply([](double v){ return std::log10(v); }); }
    [[nodiscard]] Series exp()   const { return apply([](double v){ return std::exp(v); }); }
    [[nodiscard]] Series floor() const { return apply([](double v){ return std::floor(v); }); }
    [[nodiscard]] Series ceil()  const { return apply([](double v){ return std::ceil(v); }); }
    [[nodiscard]] Series round() const { return apply([](double v){ return std::round(v); }); }

    // numpy-style clamp
    [[nodiscard]] Series clip(double lo, double hi) const {
        Series out(m_data.size());
        for (std::size_t i = 0; i < m_data.size(); ++i)
            out[i] = std::isfinite(m_data[i]) ? std::clamp(m_data[i], lo, hi) : kNaN;
        return out;
    }

    // ── comparison → Mask ───────────────────────────────────────────────────

    [[nodiscard]] Mask operator>(double rhs) const;
    [[nodiscard]] Mask operator>=(double rhs) const;
    [[nodiscard]] Mask operator<(double rhs) const;
    [[nodiscard]] Mask operator<=(double rhs) const;
    [[nodiscard]] Mask operator==(double rhs) const;
    [[nodiscard]] Mask operator!=(double rhs) const;

    [[nodiscard]] Mask operator>(const Series& rhs) const;
    [[nodiscard]] Mask operator>=(const Series& rhs) const;
    [[nodiscard]] Mask operator<(const Series& rhs) const;
    [[nodiscard]] Mask operator<=(const Series& rhs) const;
    [[nodiscard]] Mask operator==(const Series& rhs) const;
    [[nodiscard]] Mask operator!=(const Series& rhs) const;

    // between(lo, hi)  — inclusive range check
    [[nodiscard]] Mask between(double lo, double hi) const;
    [[nodiscard]] Mask between(const Series& lo, const Series& hi) const;

    // is_finite / is_missing
    [[nodiscard]] Mask is_finite()  const;
    [[nodiscard]] Mask is_missing() const;

    // ── reductions ──────────────────────────────────────────────────────────
    [[nodiscard]] double sum()  const { double s = 0.0; for (double v : m_data) if (std::isfinite(v)) s += v; return s; }
    [[nodiscard]] double mean() const;
    [[nodiscard]] double min()  const;
    [[nodiscard]] double max()  const;
    [[nodiscard]] double std_dev() const;

    // ── apply — arbitrary element-wise transform ─────────────────────────────
    [[nodiscard]] Series apply(std::function<double(double)> fn) const {
        Series out(m_data.size());
        for (std::size_t i = 0; i < m_data.size(); ++i)
            out[i] = std::isfinite(m_data[i]) ? fn(m_data[i]) : kNaN;
        return out;
    }

    // ── fill missing values ──────────────────────────────────────────────────
    [[nodiscard]] Series fill_missing(double value) const {
        Series out(m_data);
        for (double& v : out.m_data) if (!std::isfinite(v)) v = value;
        return out;
    }

    // coalesce — returns first finite value per element (like COALESCE in SQL)
    [[nodiscard]] static Series coalesce(std::initializer_list<std::reference_wrapper<const Series>> sources) {
        if (sources.size() == 0) return {};
        const std::size_t n = sources.begin()->get().size();
        Series out(n, kNaN);
        for (std::size_t i = 0; i < n; ++i) {
            for (const Series& s : sources) {
                if (i < s.size() && std::isfinite(s[i])) { out[i] = s[i]; break; }
            }
        }
        return out;
    }

private:
    std::vector<double> m_data;
};

// ─────────────────────────────────────────────────────────────────────────────
// Mask — a boolean selection array, one bool per instrument.
// Supports bitwise AND (&), OR (|), NOT (~) exactly like pandas boolean masks.
// ─────────────────────────────────────────────────────────────────────────────

class Mask {
public:
    Mask() = default;
    explicit Mask(std::vector<bool> values) : m_data(std::move(values)) {}
    explicit Mask(std::size_t n, bool fill = false) : m_data(n, fill) {}

    [[nodiscard]] std::size_t size()  const noexcept { return m_data.size(); }
    [[nodiscard]] bool empty() const noexcept { return m_data.empty(); }

    [[nodiscard]] bool operator[](std::size_t i) const noexcept { return m_data[i]; }

    // Set a single entry (useful when building a mask imperatively)
    void set(std::size_t i, bool v) noexcept { m_data[i] = v; }

    // ── bitwise mask logic ───────────────────────────────────────────────────

    [[nodiscard]] Mask operator&(const Mask& rhs) const {
        const std::size_t n = std::min(m_data.size(), rhs.m_data.size());
        Mask out(n);
        for (std::size_t i = 0; i < n; ++i) out.m_data[i] = m_data[i] & rhs.m_data[i];
        return out;
    }
    [[nodiscard]] Mask operator|(const Mask& rhs) const {
        const std::size_t n = std::min(m_data.size(), rhs.m_data.size());
        Mask out(n);
        for (std::size_t i = 0; i < n; ++i) out.m_data[i] = m_data[i] | rhs.m_data[i];
        return out;
    }
    [[nodiscard]] Mask operator~() const {
        Mask out(m_data.size());
        for (std::size_t i = 0; i < m_data.size(); ++i) out.m_data[i] = !m_data[i];
        return out;
    }

    Mask& operator&=(const Mask& rhs) { *this = *this & rhs; return *this; }
    Mask& operator|=(const Mask& rhs) { *this = *this | rhs; return *this; }

    // ── reductions ───────────────────────────────────────────────────────────
    [[nodiscard]] std::size_t count() const {
        std::size_t n = 0;
        for (bool b : m_data) if (b) ++n;
        return n;
    }
    [[nodiscard]] bool any() const { for (bool b : m_data) if (b) return true;  return false; }
    [[nodiscard]] bool all() const { for (bool b : m_data) if (!b) return false; return true; }

    [[nodiscard]] std::vector<std::size_t> which() const {
        std::vector<std::size_t> idx;
        for (std::size_t i = 0; i < m_data.size(); ++i) if (m_data[i]) idx.push_back(i);
        return idx;
    }

    // Apply mask to a Series — sets non-matching entries to NaN
    [[nodiscard]] Series select(const Series& src) const {
        Series out(src);
        for (std::size_t i = 0; i < std::min(m_data.size(), src.size()); ++i)
            if (!m_data[i]) out[i] = kNaN;
        return out;
    }

    // Apply mask to a list of ids — returns only matching ids
    [[nodiscard]] std::vector<InstrumentId> select(const std::vector<InstrumentId>& ids) const {
        std::vector<InstrumentId> out;
        out.reserve(ids.size());
        for (std::size_t i = 0; i < std::min(ids.size(), m_data.size()); ++i)
            if (m_data[i]) out.push_back(ids[i]);
        return out;
    }

    [[nodiscard]] const std::vector<bool>& raw() const noexcept { return m_data; }

private:
    std::vector<bool> m_data;
};

// ── inline Mask implementations that depend on Series ───────────────────────

#define VC_SERIES_CMP_SCALAR(op)                                               \
    inline Mask Series::operator op(double rhs) const {                        \
        Mask out(m_data.size());                                               \
        for (std::size_t i = 0; i < m_data.size(); ++i)                       \
            out.set(i, std::isfinite(m_data[i]) && m_data[i] op rhs);         \
        return out;                                                            \
    }

#define VC_SERIES_CMP_SERIES(op)                                               \
    inline Mask Series::operator op(const Series& rhs) const {                 \
        const std::size_t n = std::min(m_data.size(), rhs.size());            \
        Mask out(n);                                                           \
        for (std::size_t i = 0; i < n; ++i)                                   \
            out.set(i, std::isfinite(m_data[i]) && std::isfinite(rhs[i])      \
                       && m_data[i] op rhs[i]);                                \
        return out;                                                            \
    }

VC_SERIES_CMP_SCALAR(>)   VC_SERIES_CMP_SERIES(>)
VC_SERIES_CMP_SCALAR(>=)  VC_SERIES_CMP_SERIES(>=)
VC_SERIES_CMP_SCALAR(<)   VC_SERIES_CMP_SERIES(<)
VC_SERIES_CMP_SCALAR(<=)  VC_SERIES_CMP_SERIES(<=)
VC_SERIES_CMP_SCALAR(==)  VC_SERIES_CMP_SERIES(==)
VC_SERIES_CMP_SCALAR(!=)  VC_SERIES_CMP_SERIES(!=)

#undef VC_SERIES_CMP_SCALAR
#undef VC_SERIES_CMP_SERIES

inline Mask Series::between(double lo, double hi) const {
    Mask out(m_data.size());
    for (std::size_t i = 0; i < m_data.size(); ++i)
        out.set(i, std::isfinite(m_data[i]) && m_data[i] >= lo && m_data[i] <= hi);
    return out;
}
inline Mask Series::between(const Series& lo, const Series& hi) const {
    const std::size_t n = std::min({m_data.size(), lo.size(), hi.size()});
    Mask out(n);
    for (std::size_t i = 0; i < n; ++i)
        out.set(i, std::isfinite(m_data[i]) && std::isfinite(lo[i]) && std::isfinite(hi[i])
                   && m_data[i] >= lo[i] && m_data[i] <= hi[i]);
    return out;
}
inline Mask Series::is_finite()  const {
    Mask out(m_data.size());
    for (std::size_t i = 0; i < m_data.size(); ++i) out.set(i, std::isfinite(m_data[i]));
    return out;
}
inline Mask Series::is_missing() const { return ~is_finite(); }

inline double Series::mean() const {
    double s = 0.0; std::size_t n = 0;
    for (double v : m_data) if (std::isfinite(v)) { s += v; ++n; }
    return n ? s / n : kNaN;
}
inline double Series::min() const {
    double m = kNaN;
    for (double v : m_data) if (std::isfinite(v) && (!std::isfinite(m) || v < m)) m = v;
    return m;
}
inline double Series::max() const {
    double m = kNaN;
    for (double v : m_data) if (std::isfinite(v) && (!std::isfinite(m) || v > m)) m = v;
    return m;
}
inline double Series::std_dev() const {
    const double mu = mean();
    if (!std::isfinite(mu)) return kNaN;
    double s = 0.0; std::size_t n = 0;
    for (double v : m_data) if (std::isfinite(v)) { double d = v - mu; s += d*d; ++n; }
    return n > 1 ? std::sqrt(s / (n - 1)) : kNaN;
}

// ─────────────────────────────────────────────────────────────────────────────
// ScanRow — per-instrument context available inside a Condition lambda.
// Provides typed access to market data, candles, and indicators without any
// string parsing at all.
// ─────────────────────────────────────────────────────────────────────────────

struct ScanRow {
    InstrumentId              id;
    const InstrumentInfo*     info;
    const MarketSnapshot*     snap;
    const MarketDataView*     view;
    const IndicatorEngine*    indicators;
    Timeframe                 timeframe = Timeframe::Day1;

    // ── raw snapshot fields ──────────────────────────────────────────────────
    [[nodiscard]] double close()      const noexcept { return snap ? snap->close     : kNaN; }
    [[nodiscard]] double open()       const noexcept { return snap ? snap->open      : kNaN; }
    [[nodiscard]] double high()       const noexcept { return snap ? snap->dayHigh   : kNaN; }
    [[nodiscard]] double low()        const noexcept { return snap ? snap->dayLow    : kNaN; }
    [[nodiscard]] double last()       const noexcept { return snap ? snap->last      : kNaN; }
    [[nodiscard]] double prev_close() const noexcept { return snap ? snap->prevClose : kNaN; }
    [[nodiscard]] double volume()     const noexcept { return snap ? snap->volume    : kNaN; }
    [[nodiscard]] double turnover()   const noexcept { return snap ? snap->turnover  : kNaN; }
    [[nodiscard]] double vwap()       const noexcept { return snap ? snap->vwap      : kNaN; }
    [[nodiscard]] double bid()        const noexcept { return snap ? snap->bid       : kNaN; }
    [[nodiscard]] double ask()        const noexcept { return snap ? snap->ask       : kNaN; }
    [[nodiscard]] double bid_qty()    const noexcept { return snap ? snap->bidQty    : kNaN; }
    [[nodiscard]] double ask_qty()    const noexcept { return snap ? snap->askQty    : kNaN; }
    [[nodiscard]] double spread()     const noexcept { return snap ? snap->spread()  : kNaN; }
    [[nodiscard]] double open_interest() const noexcept { return snap ? snap->openInterest : kNaN; }

    [[nodiscard]] double change() const noexcept {
        if (!snap) return kNaN;
        return (std::isfinite(snap->close) && std::isfinite(snap->prevClose))
               ? snap->close - snap->prevClose : kNaN;
    }
    [[nodiscard]] double change_pct() const noexcept {
        if (!snap) return kNaN;
        const double chg = change();
        return (std::isfinite(chg) && std::isfinite(snap->prevClose) && snap->prevClose != 0.0)
               ? chg / snap->prevClose * 100.0 : kNaN;
    }

    // ── historical candle access ─────────────────────────────────────────────
    // offset=0 → current bar, offset=1 → previous bar, etc.
    [[nodiscard]] std::span<const Candle> candles(Timeframe tf) const {
        return view ? view->visibleSeries(id, tf) : std::span<const Candle>{};
    }
    [[nodiscard]] std::span<const Candle> candles() const { return candles(timeframe); }

    [[nodiscard]] const Candle* bar(int offset = 0) const {
        return view ? view->bar(id, timeframe, offset) : nullptr;
    }

    [[nodiscard]] double close_at(int offset) const {
        const Candle* c = bar(offset); return c ? c->close : kNaN;
    }
    [[nodiscard]] double high_at(int offset) const {
        const Candle* c = bar(offset); return c ? c->high : kNaN;
    }
    [[nodiscard]] double low_at(int offset) const {
        const Candle* c = bar(offset); return c ? c->low : kNaN;
    }
    [[nodiscard]] double volume_at(int offset) const {
        const Candle* c = bar(offset); return c ? c->volume : kNaN;
    }

    // ── indicator access ─────────────────────────────────────────────────────
    // Returns the latest (or offset) value of the named indicator.
    // params is passed directly to IndicatorEngine::latest().
    [[nodiscard]] double indicator(std::string_view name,
                                   std::span<const double> params = {},
                                   PriceSource src = PriceSource::Close,
                                   int offset = 0) const {
        if (!indicators) return kNaN;
        const Value v = indicators->latest(name, candles(), params, src, offset);
        return v.valid ? v.number : kNaN;
    }

    // Convenience wrappers for the most common indicators:
    [[nodiscard]] double sma(int period, int offset = 0) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("sma", p, PriceSource::Close, offset);
    }
    [[nodiscard]] double ema(int period, int offset = 0) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("ema", p, PriceSource::Close, offset);
    }
    [[nodiscard]] double wma(int period, int offset = 0) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("wma", p, PriceSource::Close, offset);
    }
    [[nodiscard]] double hma(int period, int offset = 0) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("hma", p, PriceSource::Close, offset);
    }
    [[nodiscard]] double rsi(int period, int offset = 0) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("rsi", p, PriceSource::Close, offset);
    }
    [[nodiscard]] double atr(int period, int offset = 0) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("atr", p, PriceSource::Close, offset);
    }
    [[nodiscard]] double macd(int fast = 12, int slow = 26, int signal = 9) const {
        const std::vector<double> p{static_cast<double>(fast), static_cast<double>(slow), static_cast<double>(signal)};
        return indicator("macd", p);
    }
    [[nodiscard]] double macd_signal(int fast = 12, int slow = 26, int signal = 9) const {
        const std::vector<double> p{static_cast<double>(fast), static_cast<double>(slow), static_cast<double>(signal)};
        return indicator("macd_signal", p);
    }
    [[nodiscard]] double macd_hist(int fast = 12, int slow = 26, int signal = 9) const {
        const std::vector<double> p{static_cast<double>(fast), static_cast<double>(slow), static_cast<double>(signal)};
        return indicator("macd_hist", p);
    }
    [[nodiscard]] double bb_upper(int period, double mult = 2.0) const {
        const std::vector<double> p{static_cast<double>(period), mult};
        return indicator("bb_upper", p);
    }
    [[nodiscard]] double bb_middle(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("bb_middle", p);
    }
    [[nodiscard]] double bb_lower(int period, double mult = 2.0) const {
        const std::vector<double> p{static_cast<double>(period), mult};
        return indicator("bb_lower", p);
    }
    [[nodiscard]] double stoch_k(int k_period, int d_period = 3) const {
        const std::vector<double> p{static_cast<double>(k_period), static_cast<double>(d_period)};
        return indicator("stoch", p);
    }
    [[nodiscard]] double stoch_d(int k_period, int d_period = 3) const {
        const std::vector<double> p{static_cast<double>(k_period), static_cast<double>(d_period)};
        return indicator("stoch_d", p);
    }
    [[nodiscard]] double cci(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("cci", p);
    }
    [[nodiscard]] double roc(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("roc", p);
    }
    [[nodiscard]] double adx(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("adx", p);
    }
    [[nodiscard]] double aroon_up(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("aroon_up", p);
    }
    [[nodiscard]] double aroon_down(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("aroon_down", p);
    }
    [[nodiscard]] double obv(int offset = 0) const { return indicator("obv", {}, PriceSource::Close, offset); }
    [[nodiscard]] double mfi(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("mfi", p);
    }
    [[nodiscard]] double cmf(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("cmf", p);
    }
    [[nodiscard]] double donchian_upper(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("donchian_upper", p);
    }
    [[nodiscard]] double donchian_lower(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("donchian_lower", p);
    }
    [[nodiscard]] double highest(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("highest", p);
    }
    [[nodiscard]] double lowest(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("lowest", p);
    }
    [[nodiscard]] double slope(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("slope", p);
    }
    [[nodiscard]] double vwap_indicator() const { return indicator("vwap"); }
    [[nodiscard]] double hist_vol(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("hist_vol", p);
    }
    [[nodiscard]] double parkinson(int period) const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("parkinson", p);
    }

    // ── cross-above / cross-below helpers ────────────────────────────────────
    // Returns true if the value crossed above/below threshold between bar[-1] and bar[0].
    [[nodiscard]] bool crosses_above(std::string_view indName, std::span<const double> params,
                                     PriceSource src = PriceSource::Close) const {
        if (!indicators) return false;
        const Value v0 = indicators->latest(indName, candles(), params, src, 0);
        const Value v1 = indicators->latest(indName, candles(), params, src, 1);
        const Candle* c0 = bar(0); const Candle* c1 = bar(1);
        if (!v0.valid || !v1.valid || !c0 || !c1) return false;
        return c1->close <= v1.number && c0->close > v0.number;
    }
    [[nodiscard]] bool crosses_below(std::string_view indName, std::span<const double> params,
                                     PriceSource src = PriceSource::Close) const {
        if (!indicators) return false;
        const Value v0 = indicators->latest(indName, candles(), params, src, 0);
        const Value v1 = indicators->latest(indName, candles(), params, src, 1);
        const Candle* c0 = bar(0); const Candle* c1 = bar(1);
        if (!v0.valid || !v1.valid || !c0 || !c1) return false;
        return c1->close >= v1.number && c0->close < v0.number;
    }

    // ── market view helpers ───────────────────────────────────────────────────
    [[nodiscard]] Value field(MarketField f, int offset = 0) const {
        return view ? view->marketValue(id, f, offset) : Value::missing();
    }
    [[nodiscard]] double relative_volume(int avg_bars = 20) const {
        return field(MarketField::RelativeVolume).valid
               ? field(MarketField::RelativeVolume).number : kNaN;
    }
    [[nodiscard]] bool is_valid() const noexcept { return snap != nullptr; }
};

// ─────────────────────────────────────────────────────────────────────────────
// Condition — a composable per-instrument predicate.
// Equivalent to a pandas row-wise boolean mask over a DataFrame.
//
// Usage:
//   Condition c = Cond::gt(MarketField::Close, 1000.0);
//   Condition d = Cond::lt(Ind::rsi(14), 30.0);
//   Condition combined = c & d;
//   scanner.run(combined, universe, store);
// ─────────────────────────────────────────────────────────────────────────────

class Condition {
public:
    using Fn = std::function<bool(const ScanRow&)>;

    Condition() = default;
    explicit Condition(Fn fn) : m_fn(std::move(fn)) {}

    [[nodiscard]] bool operator()(const ScanRow& row) const {
        return m_fn && m_fn(row);
    }
    [[nodiscard]] bool valid() const noexcept { return static_cast<bool>(m_fn); }

    [[nodiscard]] Condition operator&(const Condition& rhs) const {
        Fn a = m_fn, b = rhs.m_fn;
        return Condition([a, b](const ScanRow& r){ return a && b && a(r) && b(r); });
    }
    [[nodiscard]] Condition operator|(const Condition& rhs) const {
        Fn a = m_fn, b = rhs.m_fn;
        return Condition([a, b](const ScanRow& r){ return (a && a(r)) || (b && b(r)); });
    }
    [[nodiscard]] Condition operator!() const {
        Fn a = m_fn;
        return Condition([a](const ScanRow& r){ return a ? !a(r) : true; });
    }

    Condition& operator&=(const Condition& rhs) { *this = *this & rhs; return *this; }
    Condition& operator|=(const Condition& rhs) { *this = *this | rhs; return *this; }

private:
    Fn m_fn;
};

// ─────────────────────────────────────────────────────────────────────────────
// Cond — factory functions for common conditions.
// All are pure C++ — no string parsing.
// ─────────────────────────────────────────────────────────────────────────────

namespace Cond {

// ── market-field comparisons ─────────────────────────────────────────────────

[[nodiscard]] inline Condition gt(MarketField f, double val) {
    return Condition([f, val](const ScanRow& r){
        const Value v = r.field(f);
        return v.valid && v.number > val;
    });
}
[[nodiscard]] inline Condition ge(MarketField f, double val) {
    return Condition([f, val](const ScanRow& r){
        const Value v = r.field(f);
        return v.valid && v.number >= val;
    });
}
[[nodiscard]] inline Condition lt(MarketField f, double val) {
    return Condition([f, val](const ScanRow& r){
        const Value v = r.field(f);
        return v.valid && v.number < val;
    });
}
[[nodiscard]] inline Condition le(MarketField f, double val) {
    return Condition([f, val](const ScanRow& r){
        const Value v = r.field(f);
        return v.valid && v.number <= val;
    });
}
[[nodiscard]] inline Condition eq(MarketField f, double val) {
    return Condition([f, val](const ScanRow& r){
        const Value v = r.field(f);
        return v.valid && v.number == val;
    });
}
[[nodiscard]] inline Condition ne(MarketField f, double val) {
    return Condition([f, val](const ScanRow& r){
        const Value v = r.field(f);
        return v.valid && v.number != val;
    });
}

[[nodiscard]] inline Condition between(MarketField f, double lo, double hi) {
    return Condition([f, lo, hi](const ScanRow& r){
        const Value v = r.field(f);
        return v.valid && v.number >= lo && v.number <= hi;
    });
}

// ── field vs field comparisons ───────────────────────────────────────────────

[[nodiscard]] inline Condition gt(MarketField lhs, MarketField rhs) {
    return Condition([lhs, rhs](const ScanRow& r){
        const Value l = r.field(lhs), rv = r.field(rhs);
        return l.valid && rv.valid && l.number > rv.number;
    });
}
[[nodiscard]] inline Condition lt(MarketField lhs, MarketField rhs) {
    return Condition([lhs, rhs](const ScanRow& r){
        const Value l = r.field(lhs), rv = r.field(rhs);
        return l.valid && rv.valid && l.number < rv.number;
    });
}

// ── indicator-based conditions ───────────────────────────────────────────────
// Use Cond::indicator_gt("rsi", {14}, 30.0) or the named helpers below.

[[nodiscard]] inline Condition indicator_gt(std::string_view name, std::vector<double> params, double val,
                                             PriceSource src = PriceSource::Close, int offset = 0) {
    return Condition([n = std::string(name), p = std::move(params), val, src, offset](const ScanRow& r){
        return r.indicator(n, p, src, offset) > val;
    });
}
[[nodiscard]] inline Condition indicator_ge(std::string_view name, std::vector<double> params, double val,
                                             PriceSource src = PriceSource::Close, int offset = 0) {
    return Condition([n = std::string(name), p = std::move(params), val, src, offset](const ScanRow& r){
        return r.indicator(n, p, src, offset) >= val;
    });
}
[[nodiscard]] inline Condition indicator_lt(std::string_view name, std::vector<double> params, double val,
                                             PriceSource src = PriceSource::Close, int offset = 0) {
    return Condition([n = std::string(name), p = std::move(params), val, src, offset](const ScanRow& r){
        return r.indicator(n, p, src, offset) < val;
    });
}
[[nodiscard]] inline Condition indicator_le(std::string_view name, std::vector<double> params, double val,
                                             PriceSource src = PriceSource::Close, int offset = 0) {
    return Condition([n = std::string(name), p = std::move(params), val, src, offset](const ScanRow& r){
        return r.indicator(n, p, src, offset) <= val;
    });
}
[[nodiscard]] inline Condition indicator_between(std::string_view name, std::vector<double> params,
                                                  double lo, double hi,
                                                  PriceSource src = PriceSource::Close) {
    return Condition([n = std::string(name), p = std::move(params), lo, hi, src](const ScanRow& r){
        const double v = r.indicator(n, p, src);
        return std::isfinite(v) && v >= lo && v <= hi;
    });
}

// ── cross above / below ───────────────────────────────────────────────────────

[[nodiscard]] inline Condition cross_above(std::string_view name, std::vector<double> params,
                                            PriceSource src = PriceSource::Close) {
    return Condition([n = std::string(name), p = std::move(params), src](const ScanRow& r){
        return r.crosses_above(n, p, src);
    });
}
[[nodiscard]] inline Condition cross_below(std::string_view name, std::vector<double> params,
                                            PriceSource src = PriceSource::Close) {
    return Condition([n = std::string(name), p = std::move(params), src](const ScanRow& r){
        return r.crosses_below(n, p, src);
    });
}

// ── raw lambda ────────────────────────────────────────────────────────────────
// For anything else: just provide a C++ lambda.
// Example: Cond::lambda([](const ScanRow& r){ return r.rsi(14) < 30; })

[[nodiscard]] inline Condition lambda(std::function<bool(const ScanRow&)> fn) {
    return Condition(std::move(fn));
}

} // namespace Cond

// ─────────────────────────────────────────────────────────────────────────────
// Ind — shorthand helpers that produce a double from a ScanRow.
// Use these as arguments to Cond::lambda for multi-indicator logic.
// ─────────────────────────────────────────────────────────────────────────────

namespace Ind {

using RowFn = std::function<double(const ScanRow&)>;

[[nodiscard]] inline RowFn rsi(int period)                 { return [period](const ScanRow& r){ return r.rsi(period); }; }
[[nodiscard]] inline RowFn sma(int period)                 { return [period](const ScanRow& r){ return r.sma(period); }; }
[[nodiscard]] inline RowFn ema(int period)                 { return [period](const ScanRow& r){ return r.ema(period); }; }
[[nodiscard]] inline RowFn hma(int period)                 { return [period](const ScanRow& r){ return r.hma(period); }; }
[[nodiscard]] inline RowFn atr(int period)                 { return [period](const ScanRow& r){ return r.atr(period); }; }
[[nodiscard]] inline RowFn cci(int period)                 { return [period](const ScanRow& r){ return r.cci(period); }; }
[[nodiscard]] inline RowFn roc(int period)                 { return [period](const ScanRow& r){ return r.roc(period); }; }
[[nodiscard]] inline RowFn adx(int period)                 { return [period](const ScanRow& r){ return r.adx(period); }; }
[[nodiscard]] inline RowFn obv()                           { return [](const ScanRow& r){ return r.obv(); }; }
[[nodiscard]] inline RowFn mfi(int period)                 { return [period](const ScanRow& r){ return r.mfi(period); }; }
[[nodiscard]] inline RowFn stoch_k(int k, int d = 3)      { return [k, d](const ScanRow& r){ return r.stoch_k(k, d); }; }
[[nodiscard]] inline RowFn stoch_d(int k, int d = 3)      { return [k, d](const ScanRow& r){ return r.stoch_d(k, d); }; }
[[nodiscard]] inline RowFn bb_upper(int p, double m = 2.0){ return [p, m](const ScanRow& r){ return r.bb_upper(p, m); }; }
[[nodiscard]] inline RowFn bb_lower(int p, double m = 2.0){ return [p, m](const ScanRow& r){ return r.bb_lower(p, m); }; }
[[nodiscard]] inline RowFn highest(int period)             { return [period](const ScanRow& r){ return r.highest(period); }; }
[[nodiscard]] inline RowFn lowest(int period)              { return [period](const ScanRow& r){ return r.lowest(period); }; }
[[nodiscard]] inline RowFn slope(int period)               { return [period](const ScanRow& r){ return r.slope(period); }; }
[[nodiscard]] inline RowFn hist_vol(int period)            { return [period](const ScanRow& r){ return r.hist_vol(period); }; }
[[nodiscard]] inline RowFn vwap()                          { return [](const ScanRow& r){ return r.vwap_indicator(); }; }
[[nodiscard]] inline RowFn field(MarketField f)            { return [f](const ScanRow& r){ return r.field(f).number; }; }

} // namespace Ind

// ─────────────────────────────────────────────────────────────────────────────
// Universe columnar access — extract a whole column across all instruments.
// This is the pandas DataFrame.loc[:, "close"] equivalent.
// ─────────────────────────────────────────────────────────────────────────────

class UniverseFrame {
public:
    UniverseFrame(const std::vector<InstrumentId>& ids,
                  const MarketDataView& view,
                  const IndicatorEngine& engine)
        : m_ids(&ids), m_view(&view), m_engine(&engine) {}

    [[nodiscard]] std::size_t size() const noexcept { return m_ids->size(); }

    // Extract a market-field column across all instruments
    [[nodiscard]] Series col(MarketField f) const {
        Series out(m_ids->size());
        for (std::size_t i = 0; i < m_ids->size(); ++i) {
            const Value v = m_view->marketValue((*m_ids)[i], f);
            out[i] = v.valid ? v.number : kNaN;
        }
        return out;
    }

    // Extract the latest indicator value for all instruments
    [[nodiscard]] Series indicator(std::string_view name,
                                   std::span<const double> params = {},
                                   PriceSource src = PriceSource::Close) const {
        Series out(m_ids->size());
        for (std::size_t i = 0; i < m_ids->size(); ++i) {
            const InstrumentId id = (*m_ids)[i];
            const auto ser = m_view->visibleSeries(id, m_view->primaryTimeframe());
            const Value v = m_engine->latest(name, ser, params, src, 0);
            out[i] = v.valid ? v.number : kNaN;
        }
        return out;
    }

    // Convenience named accessors — zero string overhead
    [[nodiscard]] Series close()      const { return col(MarketField::Close); }
    [[nodiscard]] Series open()       const { return col(MarketField::Open); }
    [[nodiscard]] Series high()       const { return col(MarketField::DayHigh); }
    [[nodiscard]] Series low()        const { return col(MarketField::DayLow); }
    [[nodiscard]] Series volume()     const { return col(MarketField::Volume); }
    [[nodiscard]] Series turnover()   const { return col(MarketField::Turnover); }
    [[nodiscard]] Series change_pct() const { return col(MarketField::ChangePct); }
    [[nodiscard]] Series vwap()       const { return col(MarketField::Vwap); }
    [[nodiscard]] Series spread()     const { return col(MarketField::Spread); }

    [[nodiscard]] Series rsi(int period)   const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("rsi", p);
    }
    [[nodiscard]] Series sma(int period)   const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("sma", p);
    }
    [[nodiscard]] Series ema(int period)   const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("ema", p);
    }
    [[nodiscard]] Series atr(int period)   const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("atr", p);
    }
    [[nodiscard]] Series adx(int period)   const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("adx", p);
    }
    [[nodiscard]] Series cci(int period)   const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("cci", p);
    }
    [[nodiscard]] Series mfi(int period)   const {
        const std::vector<double> p{static_cast<double>(period)};
        return indicator("mfi", p);
    }

    // Apply a Mask to get the matching instrument ids
    [[nodiscard]] std::vector<InstrumentId> apply(const Mask& mask) const {
        return mask.select(*m_ids);
    }

    // Build a ScanRow for instrument at index i (for use with Condition)
    [[nodiscard]] ScanRow row(std::size_t i) const {
        ScanRow r;
        r.id = (*m_ids)[i];
        r.view = m_view;
        r.indicators = m_engine;
        r.snap = &m_view->snapshot(r.id);
        r.info = &m_view->instrument(r.id);
        r.timeframe = m_view->primaryTimeframe();
        return r;
    }

    // Apply a Condition to all rows — returns a Mask
    [[nodiscard]] Mask apply(const Condition& cond) const {
        Mask out(m_ids->size());
        for (std::size_t i = 0; i < m_ids->size(); ++i)
            out.set(i, cond(row(i)));
        return out;
    }

private:
    const std::vector<InstrumentId>* m_ids   = nullptr;
    const MarketDataView*            m_view   = nullptr;
    const IndicatorEngine*           m_engine = nullptr;
};

// ─────────────────────────────────────────────────────────────────────────────
// ScannerBuilder — fluent C++ builder for ScannerDefinition.
// All filter and ranking expressions are plain C++ lambdas — no strings.
//
// Example:
//   auto def = ScannerBuilder{}
//                  .filter(Cond::gt(MarketField::Close, 1000.0))
//                  .filter(Cond::lt(Ind::rsi(14), 30.0))
//                  .rank_by(Ind::field(MarketField::ChangePct), false)
//                  .limit(10)
//                  .build();
//
// The builder produces a ScannerDefinition that can be passed to Scanner::run()
// exactly like one created from fromText().
// ─────────────────────────────────────────────────────────────────────────────

class ScannerBuilder {
public:
    // Append a Condition — all filters are ANDed together.
    ScannerBuilder& filter(Condition cond) {
        m_filters.push_back(std::move(cond));
        return *this;
    }

    // Append a lambda-based filter: builder.filter([](const ScanRow& r){ return r.rsi(14) < 30; })
    ScannerBuilder& filter(std::function<bool(const ScanRow&)> fn) {
        return filter(Condition(std::move(fn)));
    }

    // Set the name for diagnostics / serialization.
    ScannerBuilder& name(std::string n) { m_name = std::move(n); return *this; }

    // Set universe name (resolved by UniverseManager when running).
    ScannerBuilder& universe(std::string u) { m_universe = std::move(u); return *this; }

    // Rank by a per-row double accessor. ascending=false → highest first.
    ScannerBuilder& rank_by(std::function<double(const ScanRow&)> fn, bool ascending = false) {
        m_rankFn = std::move(fn);
        m_rankAscending = ascending;
        return *this;
    }

    // Rank by a known MarketField (most convenient).
    ScannerBuilder& rank_by(MarketField f, bool ascending = false) {
        return rank_by([f](const ScanRow& r){ return r.field(f).number; }, ascending);
    }

    // Limit number of returned rows (0 = unlimited).
    ScannerBuilder& limit(std::size_t n) { m_limit = n; return *this; }

    // Add a named value to compute for each matched row.
    // Example: builder.value("rsi14", [](const ScanRow& r){ return r.rsi(14); })
    ScannerBuilder& value(std::string nm, std::function<double(const ScanRow&)> fn) {
        m_values.emplace_back(std::move(nm), std::move(fn));
        return *this;
    }

    // Build and return the ScannerDefinition.
    // No string expressions — all filters and rank expressions are C++ lambdas.
    // The callables are bridged from (ScanRow&) → (InstrumentId, MarketDataView&, IndicatorEngine&)
    // so they fit the CppFilterFn / CppScalarFn / CppValueEntry slots in ScannerDefinition.
    [[nodiscard]] ScannerDefinition build() const {
        ScannerDefinition def;
        def.name          = m_name.empty() ? "scanner" : m_name;
        def.universe      = m_universe;
        def.limit         = m_limit;
        def.rankAscending = m_rankAscending;

        // Helper: build a ScanRow from raw components (no allocation).
        auto makeRow = [](InstrumentId id,
                           const MarketDataView& view,
                           const IndicatorEngine& eng) -> ScanRow {
            ScanRow r;
            r.id         = id;
            r.view       = &view;
            r.indicators = &eng;
            r.snap       = &view.snapshot(id);
            r.info       = &view.instrument(id);
            r.timeframe  = view.primaryTimeframe();
            return r;
        };

        // Bridge Condition lambdas → CppFilterFn.
        if (!m_filters.empty()) {
            std::vector<Condition> fv = m_filters;
            def.cppFilter = [fv, makeRow](InstrumentId id,
                                           const MarketDataView& view,
                                           const IndicatorEngine& eng) -> bool {
                const ScanRow row = makeRow(id, view, eng);
                for (const Condition& c : fv) if (!c(row)) return false;
                return true;
            };
        }

        // Bridge rank fn → CppScalarFn.
        if (m_rankFn) {
            auto rfn = m_rankFn;
            def.cppRankBy = [rfn, makeRow](InstrumentId id,
                                            const MarketDataView& view,
                                            const IndicatorEngine& eng) -> double {
                return rfn(makeRow(id, view, eng));
            };
        }

        // Bridge value fns → CppValueEntry list.
        for (const auto& [nm, vfn] : m_values) {
            CppValueEntry entry;
            entry.name = nm;
            auto fn = vfn;
            entry.fn = [fn, makeRow](InstrumentId id,
                                      const MarketDataView& view,
                                      const IndicatorEngine& eng) -> double {
                return fn(makeRow(id, view, eng));
            };
            def.cppValues.push_back(std::move(entry));
        }

        return def;
    }

    // ── convenience: run directly without building an intermediate def ────────
    [[nodiscard]] Result<ScannerResult> run(Scanner& scanner,
                                             const Universe& universe,
                                             const MarketDataStore& market,
                                             const FundamentalStore* fundamentals = nullptr,
                                             const OptionsData* options = nullptr,
                                             const RunOptions& opts = {}) const {
        return scanner.run(build(), universe, market, fundamentals, options, opts);
    }

private:
    std::string m_name;
    std::string m_universe;
    std::size_t m_limit = 0;
    bool m_rankAscending = false;
    std::vector<Condition> m_filters;
    std::function<double(const ScanRow&)> m_rankFn;
    std::vector<std::pair<std::string, std::function<double(const ScanRow&)>>> m_values;
};

} // namespace vc::scanner
