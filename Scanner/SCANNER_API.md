# Venom Scanner C++20 API Reference (`SCANNER_API.md`)

**Version:** `1.0.0` (`vc::scanner::kVersion`)  
**Namespace:** `vc::scanner`  
**Umbrella Header:** [`include/venom/scanner/venom_scanner.h`](include/venom/scanner/venom_scanner.h)  
**Standard:** C++20

Venom Scanner is a **high-performance, broker-, exchange-, database-, and transport-independent** stock, derivatives, and multi-asset scanner library. The library performs **zero network, disk, or database I/O** — the host application supplies all market, fundamental, and options data through structured C++ data objects and function parameters.

---

## Table of Contents

1. [Architecture](#1-architecture)
2. [Installation & CMake Integration](#2-installation--cmake-integration)
3. [Public API Overview](#3-public-api-overview)
4. [Data Structures](#4-data-structures)
5. [Universe Selection & Management](#5-universe-selection--management)
6. [Pure C++ Condition & Columnar API (`condition.h`)](#6-pure-c-condition--columnar-api-conditionh)
7. [Operators & Predicates](#7-operators--predicates)
8. [Technical Indicator Engine](#8-technical-indicator-engine)
9. [Fundamental Analysis Engine](#9-fundamental-analysis-engine)
10. [Options & Derivatives Scanner](#10-options--derivatives-scanner)
11. [Custom Indicators](#11-custom-indicators)
12. [Custom Scanner Creation (`ScannerBuilder` & `ScannerDefinition`)](#12-custom-scanner-creation-scannerbuilder--scannerdefinition)
13. [Event-Driven Scanning](#13-event-driven-scanning)
14. [Incremental Updates (`IncrementalScanner`)](#14-incremental-updates-incrementalscanner)
15. [Multithreading & Thread Safety](#15-multithreading--thread-safety)
16. [Historical Scanning & Backtesting](#16-historical-scanning--backtesting)
17. [Error Handling & Missing-Data Semantics](#17-error-handling--missing-data-semantics)
18. [Performance Considerations](#18-performance-considerations)
19. [Measured Benchmarks](#19-measured-benchmarks)
20. [Complete Working Examples (13 Scenarios)](#20-complete-working-examples-13-scenarios)
21. [Live GEX, REST Limits & Absorption](#21-live-gex-rest-limits--absorption)

---

## 1. Architecture

Venom Scanner is organized into 12 modular components with a strict separation between the public headers (`include/venom/scanner/`) and internal implementation (`src/`, `src/internal/`):

1. **Universe Manager** (`universe.h` / `src/universe.cpp`) — named universes, inclusion/exclusion lists, set algebra (union, intersection, difference), and point-in-time `UniverseTimeline`.
2. **Market Data Input Interface** (`market_data.h`, `types.h` / `src/market_data.cpp`) — contiguous `MarketDataStore` and zero-copy `MarketDataView` for snapshots, multi-timeframe candles, trades, and order books.
3. **Fundamental Data Input Interface** (`fundamentals.h` / `src/fundamentals.cpp`) — `FundamentalStore` with `availabilityTimestamp` for point-in-time look-ahead prevention.
4. **C++ Condition & Columnar Builder** (`condition.h`) — numpy/pandas-style `Series`, `Mask`, `UniverseFrame`, `ScanRow`, `Cond`, and `ScannerBuilder` (plus optional `CompiledExpression` / `expression.h` for serialized configs).
5. **Scanner Execution Engine** (`scanner.h` / `src/scanner.cpp`, `src/internal/engine.h`) — parallel chunked evaluation, cancellation, execution timeouts, and diagnostic reporting.
6. **Technical Indicator Engine** (`indicators.h` / `src/indicators.cpp`, `src/indicator_engine.cpp`) — 95 built-in indicators plus user-registered custom indicators.
7. **Fundamental Analysis Engine** (`fundamentals.h` / `src/fundamentals.cpp`) — 60+ derived valuation, profitability, growth, leverage, and cash-flow metrics.
8. **Options & Derivatives Scanner** (`options.h` / `src/options.cpp`) — option chains, Greeks, IV rank/percentile, PCR, max pain, and unusual OI/volume detection.
9. **Cross-Sectional Ranking Engine** (`ranking.h` / `src/ranking.cpp`) — dense ranking, percentiles, z-scores, and weighted composite scoring.
10. **Event-Driven Scanner** (`events.h` / `src/events.cpp`) — edge-triggered (`Enter`/`Exit`), level-triggered, cooldown, duplicate suppression, and JSON state persistence.
11. **Historical Scanner / Backtesting Engine** (`history.h` / `src/history.cpp`) — bar-by-bar replay with strict `asOf` look-ahead rejection and `lookaheadRejected` auditing.
12. **Incremental Scanner & Serialization** (`incremental.h`, `serialize.h` / `src/incremental.cpp`, `src/serialize.cpp`) — revision-tracked caching of untouched instruments and JSON export.

```
Host Data (MarketDataStore, FundamentalStore, OptionsData)
        │
        ▼
  MarketDataView (zero-copy asOf + warmup slice)
        │
        ├──► UniverseManager / UniverseTimeline ──► InstrumentId[]
        │
        ├──► C++ Condition API (ScannerBuilder / Series / Mask / ScanRow)
        │         └──► IndicatorEngine / FundamentalEngine / OptionsData
        │
        └──► Scanner::run() (ThreadPool chunked parallel evaluation)
                  ├──► Cross-Sectional Ranking / Composite Score
                  ├──► IncrementalScanner (revision-based cache)
                  ├──► EventDrivenScanner (Enter / Exit / Cooldown)
                  └──► HistoricalScanner (asOf replay, no look-ahead)
                            │
                            ▼
                      ScannerResult (rows, stats, toJson())
```

---

## 2. Installation & CMake Integration

### Build Requirements
- C++20 compiler (GCC 11+, Clang 14+, or MSVC 19.30+)
- CMake 3.16+

### Building the Library, Tests, and Benchmarks

```bash
cmake -B build -DVENOM_SCANNER_BUILD_TESTS=ON -DVENOM_SCANNER_BUILD_BENCHMARKS=ON
cmake --build build --config Release
```

### Linking in Your Project (`CMakeLists.txt`)

```cmake
add_subdirectory(path/to/Scanner)

target_link_libraries(your_app PRIVATE venom_scanner)
target_compile_features(your_app PRIVATE cxx_std_20)
```

Include the single umbrella header in C++:

```cpp
#include "venom/scanner/venom_scanner.h"
```

---

## 3. Public API Overview

| Class / Struct | Header | Purpose |
|---|---|---|
| `Scanner` | `scanner.h` | Main execution engine; owns `ScannerConfig`, `IndicatorEngine`, and `ThreadPool`. |
| `ScannerDefinition` | `scanner.h` | Immutable scan specification (universe, filter, rank, limit, values, scores). |
| `ScannerBuilder` | `condition.h` | Fluent pure-C++ builder producing `ScannerDefinition` with lambdas/functors. |
| `Series`, `Mask`, `UniverseFrame` | `condition.h` | Numpy/pandas-style vectorized column arithmetic and boolean masking. |
| `ScanRow`, `Condition`, `Cond`, `Ind` | `condition.h` | Composable per-instrument C++ predicates and typed indicator accessors. |
| `RunOptions` | `scanner.h` | Per-run overrides (`asOf`, `warmupBars`, `maxExecutionMs`, `maxResults`, `cancel`). |
| `ScannerResult`, `InstrumentResult`, `ScanStats` | `scanner.h` | Matched rows, calculated values, rankings, timing breakdown, diagnostics. |
| `IncrementalScanner` | `incremental.h` | Caches per-instrument evaluation results using `MarketDataStore::revision()`. |

---

## 4. Data Structures

All core types live in [`include/venom/scanner/types.h`](include/venom/scanner/types.h):

- **Identifiers & Time:**
  - `InstrumentId` (`std::uint32_t`, dense 0-based index, `kInvalidInstrument` = max)
  - `TimestampNs` (`std::int64_t`, UTC nanoseconds since Unix epoch; `kNoTimestamp = 0`)
  - `DurationNs` (`std::int64_t`, nanoseconds)
- **Missing-Data Value (`Value`):**
  - `double number = kNaN; bool valid = false;`
  - Missing values are **never** treated as `0.0`. Use `Value::of(v)` and `Value::missing()`.
- **Enums:**
  - `AssetClass`: `Equity`, `Future`, `Option`, `Index`, `Etf`, `Commodity`, `Currency`, `Bond`, `Other`
  - `Timeframe`: `Tick`, `Second1`, `Second5`, `Minute1`, `Minute5`, `Minute15`, `Hour1`, `Day1`, `Week1`, `Month1`
  - `MarketStatus`: `Unknown`, `PreOpen`, `Open`, `Closed`, `Halted`, `Auction`
  - `OptionRight`: `Call`, `Put`, `Unknown`
  - `TradeSide`: `Unknown`, `Buy`, `Sell`
- **Market Data Records:**
  - `InstrumentInfo`: `id`, `symbol`, `name`, `exchange`, `currency`, `assetClass`, `sector`, `industry`, `lotSize`, `tickSize`, `contractMultiplier`, `isIndex`, `supportsOptions`
  - `Candle`: `openTime`, `open`, `high`, `low`, `close`, `volume`, `turnover`, `openInterest` (helpers: `isValid()`, `bullish()`, `range()`, `typical()`, `median()`, `merge()`)
  - `MarketSnapshot`: `timestamp`, `last`, `open`, `high`, `low`, `close`, `prevClose`, `bid`, `ask`, `bidQty`, `askQty`, `lastQty`, `volume`, `avgPrice`, `turnover`, `vwap`, `openInterest`, `prevOpenInterest`, `settlementPrice`, `upperCircuit`, `lowerCircuit`, `dayHigh`, `dayLow`, `status`
  - `Tick`, `Trade`, `OrderBook` (up to `kMaxDepthLevels = 20` bid/ask `DepthLevel`s)
  - `SessionInfo`: `sessionOpen`, `sessionClose`, `timezoneOffsetMinutes`, `isTradingDay`, `isExpiryDay`, `expiryTimestamp`, `calendarId`
- **Market Fields (`MarketField`):**
  - `Last`, `Open`, `High`, `Low`, `Close`, `PrevClose`, `Change`, `ChangePct`, `Volume`, `Turnover`, `Vwap`, `AvgPrice`, `Bid`, `Ask`, `BidQty`, `AskQty`, `LastQty`, `Spread`, `SpreadPct`, `Microprice`, `OpenInterest`, `PrevOpenInterest`, `OiChangePct`, `DayHigh`, `DayLow`, `PrevDayHigh`, `PrevDayLow`, `GapPct`, `GapUp`, `GapDown`, `UpperCircuit`, `LowerCircuit`, `SettlementPrice`, `Timestamp`, `RelativeVolume`, `VolumeSurge`, `ConsecutiveBull`, `ConsecutiveBear`, `LargeCandle`, `NewIntradayHigh`, `NewIntradayLow`, `PriceVelocity`, `TickMomentum`, `ShortTermVolatility`, `TradeImbalance`, `CumDelta`, `LargeTradeRatio`, `BidAskImbalance`, `DepthImbalance`, `SpreadWidening`, `LiquidityDisappearance`, `TradeFrequency`, `AvgTradeSize`, `DayRangePct`, `DistFromDayHighPct`, `DistFromDayLowPct`, `DistFromVwapPct`, `DistFromVwapStd`, `VwapCrossAbove`, `VwapCrossBelow`, `HigherHigh`, `HigherLow`, `LowerHigh`, `LowerLow`, `IsOption`, `IsFuture`.

---

## 5. Universe Selection & Management

[`include/venom/scanner/universe.h`](include/venom/scanner/universe.h) provides:

- **`Universe`**: holds a deduplicated `std::vector<InstrumentId>`.
  - `add(id)`, `remove(id)`, `contains(id)`, `size()`, `empty()`, `ids()`
  - Set operations:
    - `u1.unite(u2)` — union
    - `u1.intersect(u2)` — intersection
    - `u1.exclude(u2)` — set difference (`u1 \ u2`)
  - Factory methods: `Universe::all(store)`, `Universe::byExchange(store, "NSE")`, `Universe::byAssetClass(store, AssetClass::Equity)`, `Universe::bySector(store, "Banking")`, `Universe::byIndustry(store, ...)`
- **`UniverseManager`**: maps named universes (e.g., `"NIFTY50"`, `"NIFTY500"`, `"BANKNIFTY"`) without hardcoding constituents:
  - `define(name, symbols, base = "", include = {}, exclude = {}, filter = "")`
  - `resolve(name, store)` returns `UniverseResolution` (`defined`, `universe`, `missingSymbols`)
- **`UniverseTimeline`**: tracks universe membership changes over time (`add(timestamp, universe)`, `at(timestamp)`) for historical scans without survivorship bias.

### Live subscription capacity

The host application supplies its own active-symbol limit and the number of
slots to keep free for other uses. `DynamicSubscriptionManager` then selects
from a prioritized candidate list, preserving its order. No broker names,
network connections, or vendor limits are built into the library.

```cpp
// Example host configuration for a dummy broker: 100 total slots,
// with 50 held back for other requests. Use a different configuration
// for each host-side broker adapter.
SubscriptionCapacity dummyCapacity{
    .maxActiveSymbols = 100,
    .reservedSymbols = 50,
};
auto selected = DynamicSubscriptionManager::select(
    rankedCandidates, dummyCapacity);
// selected.symbols contains up to 50 candidates;
// selected.skippedSymbols reports candidates left out.
```

`availableSymbols()` is `maxActiveSymbols - reservedSymbols`, floored at zero.
The selector does not truncate the research universe; pass the resulting
symbols only to the live subscription layer. Candidate ranking and subscription
rotation remain responsibilities of the host application.

## 21. Live GEX, REST Limits & Absorption

The real-time helpers are broker-independent. The host separately configures
WebSocket capacity with `SubscriptionCapacity` and REST quotas with
`BrokerRequestScheduler`. A REST quota is consumed only when `tryAcquire`
returns true; release it after the request completes. Endpoint quotas add a
second limit on top of the global request rate and concurrency limits.

`planGexRequests(universe, market, strikeStep, 5)` produces one request plan
per option-enabled underlying, centered on ATM and spanning five strikes on
each side. The adapter should fetch the range as one chain response when its
API supports that shape, then submit validated contracts to `OptionsData`.
The planner is independent of the WebSocket subscription list, so it can cover
the full universe while the host enforces REST quotas.

`gexLevels(universe, topN, options, market, config)` returns up to `topN`
positive and `topN` negative strike concentrations for each underlying.
Calls contribute positive exposure and puts negative exposure; exposure uses
gamma × open interest × spot² × configured contract multiplier × scale. This is
a configurable convention, not a claim about broker-provided dealer positions.
Missing gamma or OI is skipped rather than fabricated.

`OrderflowAnalyticsEngine` accepts executed `Trade` events, classifies them
using supplied side, then contemporaneous bid/ask, then tick rule, and retains
a bounded per-instrument history. Quote updates should not be passed as trades.
`vwapLevels`, `marketLevels`, and `AbsorptionDetectionEngine::isAbsorption`
provide current VWAP/GEX context and return qualifying absorption signals for
the requested universe. The initial detector requires directional executed
volume, low price displacement, and proximity to a supplied level; tune its
thresholds for the feed and instrument. All fetching, retries, refresh timing,
and scheduler admission remain in the host adapter.

For a cached GEX-specific scanner, include
`venom/scanner/custom_scanners/gex_absorption_scanner.h`. Call
`GexAbsorptionScanner::refreshGex()` after option-chain refreshes and `scan()`
on orderflow updates. It retains the strongest positive and negative GEX strike
per symbol between refreshes. Buyer absorption requires aggressive selling at
positive GEX without meaningful downside progress; seller absorption requires
aggressive buying at negative GEX without meaningful upside progress. Both
directions require volume to exceed the preceding equal-sized window by the
configured ratio; until enough trade history exists, no signal is returned.

---

## 6. Pure C++ Condition & Columnar API (`condition.h`)

[`include/venom/scanner/condition.h`](include/venom/scanner/condition.h) provides two complementary C++ interfaces:

### A. Vectorized Columnar API (`UniverseFrame`, `Series`, `Mask`)
Works like NumPy/Pandas DataFrames over a universe of instruments:

```cpp
MarketDataView view(store);
UniverseFrame df(universe.ids(), view, scanner.indicators());

Series closes = df.close();
Series rsi14  = df.rsi(14);
Series sma200 = df.indicator("sma", std::vector<double>{200.0});

Mask hits = (closes > 1000.0) & (rsi14 < 30.0) & (closes > sma200);
std::vector<InstrumentId> matchedIds = df.apply(hits);
```

### B. Per-Row Predicate & Builder API (`ScanRow`, `Condition`, `Cond`, `ScannerBuilder`)
Composes C++ lambdas and factory predicates into a `ScannerDefinition` that executes in parallel inside `Scanner::run()`:

```cpp
auto def = ScannerBuilder{}
    .name("oversold_leaders")
    .filter(Cond::gt(MarketField::Close, 1000.0))
    .filter([](const ScanRow& r) { return r.rsi(14) < 30.0 && r.close() > r.sma(200); })
    .value("rsi14", [](const ScanRow& r) { return r.rsi(14); })
    .rank_by(MarketField::ChangePct, false)
    .limit(10)
    .build();

auto result = scanner.run(def, universe, store);
```

---

## 7. Operators & Predicates

### `Series` Operators (Vectorized, NaN-safe)
- **Arithmetic:** `+`, `-`, `*`, `/`, unary `-`, `.pow(exp)`, `.abs()`, `.sqrt()`, `.log()`, `.log10()`, `.exp()`, `.floor()`, `.ceil()`, `.round()`, `.clip(lo, hi)`, `.apply(fn)`, `.fill_missing(v)`, `Series::coalesce({s1, s2, ...})`
- **Comparisons (return `Mask`):** `>`, `>=`, `<`, `<=`, `==`, `!=`, `.between(lo, hi)`, `.is_finite()`, `.is_missing()`
- **Reductions:** `.sum()`, `.mean()`, `.min()`, `.max()`, `.std_dev()`

### `Mask` Operators
- **Boolean Logic:** `&` (AND), `|` (OR), `~` (NOT), `&=`, `|=`
- **Reductions & Selection:** `.count()`, `.any()`, `.all()`, `.which()`, `.select(Series)`, `.select(ids)`

### `Cond` & `Condition` Operators
- **Logical Composition:** `c1 & c2`, `c1 | c2`, `!c1`, `&=`, `|=`
- **Field Predicates:** `Cond::gt`, `Cond::ge`, `Cond::lt`, `Cond::le`, `Cond::eq`, `Cond::ne`, `Cond::between`
- **Indicator Predicates:** `Cond::indicator_gt`, `Cond::indicator_ge`, `Cond::indicator_lt`, `Cond::indicator_le`, `Cond::indicator_between`
- **Crossovers:** `Cond::cross_above(name, params, src)`, `Cond::cross_below(name, params, src)` (also `ScanRow::crosses_above`, `ScanRow::crosses_below`)
- **Custom Lambda:** `Cond::lambda([](const ScanRow& r) -> bool { ... })`

---

## 8. Technical Indicator Engine

95 built-in indicators are registered in `IndicatorRegistry` ([`src/indicators.cpp`](src/indicators.cpp)) and accessible via `IndicatorEngine::compute()`, `IndicatorEngine::latest()`, `ScanRow::indicator()`, or `UniverseFrame::indicator()`.

| Category | Indicator Name | Args (min–max) | Source? | Notes |
|---|---|---|---|---|
| **Moving Averages** | `sma`, `ema`, `wma`, `vwma`, `hma`, `dema`, `tema`, `kama`, `zlema`, `smma` | 1–1 (`period`) | Yes | Default source: `Close` |
| **Momentum** | `rsi`, `cci`, `roc`, `momentum`, `trix` | 1–1 (`period`) | Yes | `cci` defaults to `HLC3` |
| | `williams_r`, `adx`, `plus_di`, `minus_di`, `aroon_up`, `aroon_down` | 1–1 (`period`) | No | OHLC-based |
| | `macd`, `macd_signal`, `macd_hist` | 3–3 (`fast, slow, sig`) | No | Typical: `12, 26, 9` |
| | `stoch`, `stoch_d` | 2–3 (`k, d [, smooth]`) | No | Typical: `14, 3` |
| | `stoch_rsi` | 1–3 (`rsiP, stochP, d`) | No | |
| | `ultimate` | 3–3 (`p1, p2, p3`) | No | Typical: `7, 14, 28` |
| **Volatility** | `atr`, `atr_pct` | 1–1 (`period`) | No | |
| | `bb_upper`, `bb_middle`, `bb_lower`, `bb_width`, `bb_percent` | 1–2 (`period [, mult]`) | Yes | Default mult: `2.0` |
| | `keltner_upper`, `keltner_middle`, `keltner_lower` | 1–2 (`period [, mult]`) | No | |
| | `donchian_upper`, `donchian_middle`, `donchian_lower` | 1–1 (`period`) | No | |
| | `hist_vol`, `realized_vol`, `stddev` | 1–1 (`period`) | Yes | |
| | `squeeze` | 2–2 (`bbPeriod, kcPeriod`) | No | BB inside KC |
| | `parkinson`, `garman_klass`, `rogers_satchell` | 1–1 (`period`) | No | Range-based vol |
| **Volume** | `obv`, `ad`, `vwap` | 0–0 | No | |
| | `cmf`, `mfi`, `force_index`, `anchored_vwap` | 1–1 | No | |
| | `rel_volume` | 1–1 (`period`) | No | Default source: `Volume` |
| | `volume_osc` | 2–2 (`fast, slow`) | No | |
| | `poc`, `vah`, `val` | 1–2 (`period [, bins]`) | No | Volume profile |
| **Candlestick & Price Action** | `engulfing_bull`, `engulfing_bear`, `doji`, `hammer`, `shooting_star`, `morning_star`, `evening_star`, `inside_bar`, `outside_bar`, `pin_bar`, `higher_high`, `higher_low`, `lower_high`, `lower_low`, `consecutive_bull`, `consecutive_bear`, `reversal_candle`, `gap_up`, `gap_down` | 0–0 | No | Returns `1.0` / `0.0` (or streak count) |
| | `swing_high`, `swing_low`, `breakout`, `breakdown`, `support`, `resistance`, `large_candle`, `price_compression`, `price_expansion` | 1–1 | No | |
| **Series Helpers** | `highest`, `lowest`, `sum`, `avg`, `change`, `pct_change`, `slope` | 1–1 (`period`) | Yes | |

---

## 9. Fundamental Analysis Engine

[`include/venom/scanner/fundamentals.h`](include/venom/scanner/fundamentals.h) and [`src/fundamentals.cpp`](src/fundamentals.cpp) support raw supplied metrics plus 60+ automatically derived ratios via `FundamentalEngine::value(store, id, metric, marketView, asOf)`:

- **Valuation:** `pe` (`trailing_pe`, `price_to_earnings`), `forward_pe`, `pb` (`price_to_book`), `ps` (`price_to_sales`), `pcf` (`price_to_cash_flow`), `pfcf` (`price_to_free_cash_flow`), `enterprise_value` (`ev`), `ev_ebitda`, `ev_ebit`, `ev_sales`, `peg`, `earnings_yield`, `fcf_yield`, `dividend_yield`, `book_value_per_share`
- **Profitability & Returns:** `gross_margin`, `operating_margin`, `ebitda`, `ebitda_margin`, `net_profit_margin`, `roe` (`return_on_equity`), `roa` (`return_on_assets`), `roic`, `roce`, `asset_turnover`
- **Per-Share & Growth:** `eps`, `diluted_eps`, `basic_eps`, `revenue_growth`, `quarterly_revenue_growth`, `revenue_cagr_3y`, `revenue_cagr_5y`, `earnings_growth`, `eps_growth`, `ebitda_growth`, `operating_profit_growth`, `fcf_growth`, `book_value_growth`, `dividend_growth`
- **Leverage & Liquidity:** `total_debt`, `net_debt`, `debt_to_equity`, `debt_to_assets`, `net_debt_ebitda`, `interest_coverage`, `current_ratio`, `quick_ratio`, `cash_ratio`, `working_capital`
- **Cash Flow & Dividends:** `free_cash_flow`, `cash_conversion`, `capex_to_revenue`, `ocf_per_share`, `fcf_per_share`, `payout_ratio`, `dividend_coverage_eps`, `dividend_coverage_fcf`, `altman_z`, `earnings_surprise`, `consensus_eps`, `consensus_revenue`, `dilution`

Check metric existence at runtime with `FundamentalEngine::isKnownMetric(name)`.

---

## 10. Options & Derivatives Scanner

[`include/venom/scanner/options.h`](include/venom/scanner/options.h) manages option chains supplied externally via `OptionsData::addContract(OptionContract)`:

- **`OptionContract`**: `id`, `underlying`, `symbol`, `strike`, `expiry`, `right` (`Call`/`Put`), `ltp`, `bid`, `ask`, `volume`, `openInterest`, `prevOpenInterest`, `iv`, `delta`, `gamma`, `theta`, `vega`, `rho`, `timestamp`
- **Analytics (`OptionsData::chainStats(underlying, spot, asOf)` -> `OptionChainStats`):**
  - `callOi`, `putOi`, `totalOi`, `callVolume`, `putVolume`, `pcr` (Put-Call Ratio by OI), `volumePcr`, `maxPainStrike`, `atmIv`, `ivSkew`, `ivTermSlope`, `gammaExposure`, `unusualVolumeCount`, `oiBuildupCount`, `straddlePrice`
- **Contract-Level Filtering:** `OptionsData::contractsFor(underlying, asOf)` and `OptionsData::scanContracts(underlying, predicate, asOf)` for custom C++ option chain filters.

---

## 11. Custom Indicators

Register custom C++ indicators on any `Scanner`'s `IndicatorEngine` (or standalone `IndicatorEngine`):

```cpp
scanner.indicators().registerIndicator(
    "mid_range",
    1, 1,   // minArgs, maxArgs
    false,  // acceptsSource
    [](const IndicatorInput& in, std::vector<double>& out) {
        const int period = static_cast<int>(in.params[0]);
        out.assign(in.candles.size(), kNaN);
        for (std::size_t i = static_cast<std::size_t>(period - 1); i < in.candles.size(); ++i) {
            double hi = -kInf, lo = kInf;
            for (int k = 0; k < period; ++k) {
                hi = std::max(hi, in.candles[i - k].high);
                lo = std::min(lo, in.candles[i - k].low);
            }
            out[i] = (hi + lo) * 0.5;
        }
    });
```

---

## 12. Custom Scanner Creation (`ScannerBuilder` & `ScannerDefinition`)

Use `ScannerBuilder` in pure C++ (`condition.h`) to construct reusable `ScannerDefinition` objects:

```cpp
ScannerDefinition def = ScannerBuilder{}
    .name("momentum_breakout")
    .universe("NIFTY50")
    .filter(Cond::gt(MarketField::Close, 500.0))
    .filter([](const ScanRow& r) { return r.close() > r.highest(20); })
    .value("atr14", [](const ScanRow& r) { return r.atr(14); })
    .rank_by(MarketField::ChangePct, false)
    .limit(20)
    .build();
```

`ScannerDefinition` can also be serialized/deserialized via `toJson()` / `ScannerDefinition::fromJson()` when persistence is needed.

---

## 13. Event-Driven Scanning

[`include/venom/scanner/events.h`](include/venom/scanner/events.h) provides `EventDrivenScanner`:

- **`EventMode::Edge`**: emits `EventType::Enter` when condition transitions `false -> true`, and `EventType::Exit` when exit condition transitions `false -> true` (or entry becomes false).
- **`EventMode::Level`**: emits repeatedly while active, respecting `EventRule::cooldownMs`.
- **Incremental:** pass `std::span<const InstrumentId> changed` to `update()` to evaluate only instruments that ticked.
- **State Persistence:** `saveStateJson()` / `loadStateJson(json)` and `isActive(id)`.

---

## 14. Incremental Updates (`IncrementalScanner`)

[`include/venom/scanner/incremental.h`](include/venom/scanner/incremental.h) caches per-instrument results keyed by `MarketDataStore::instrumentRevision(id)`:

- On each `IncrementalScanner::run(definition, universe, market, ...)`, only instruments whose revision changed since the last run are re-evaluated.
- `IncrementalStats` reports `dirtyCount`, `cachedCount`, `totalCount`, and `fullScan`.
- Call `invalidate()` or `invalidate(id)` to force recomputation (e.g., when fundamentals change).

---

## 15. Multithreading & Thread Safety

- Configure via `ScannerConfig::parallel = true`, `ScannerConfig::threadCount` (`0` = hardware concurrency), and `ScannerConfig::chunkSize` (default `64`).
- Each `Scanner` owns an internal `ThreadPool` and scratch buffers; independent `Scanner` instances run concurrently with zero shared mutable state.
- `MarketDataStore`, `MarketDataView`, `FundamentalStore`, and `OptionsData` are safe for concurrent reads during `Scanner::run()`.

---

## 16. Historical Scanning & Backtesting

[`include/venom/scanner/history.h`](include/venom/scanner/history.h) provides `HistoricalScanner::run(scanner, definition, dataset, options)`:

- Iterates over bar timestamps in `[options.start, options.end]` with optional `step`, `maxFrames`, and `warmupBars`.
- Creates a zero-copy `MarketDataView` at each `timestamp`, strictly hiding any candles, snapshots, fundamentals (`availabilityTimestamp > timestamp`), or option contracts (`contract.timestamp > timestamp`) from the future.
- `HistoricalScanResult::lookaheadRejected` counts how many future snapshots/contracts were deliberately hidden, providing an audit signal against look-ahead bias.

---

## 17. Error Handling & Missing-Data Semantics

- Public operations return `Result<T>` (`hasValue()`, `operator bool()`, `value()`, `error()`, `valueOr(fallback)`), avoiding exceptions on hot paths.
- Missing numbers are `kNaN` (`Value::valid == false`), **never `0.0`**. Comparisons against `kNaN` evaluate to `false` in `Series`, `Mask`, `Cond`, and `Scanner::run()`.

---

## 18. Performance Considerations

- Dense contiguous `InstrumentId` indexing (`0 .. N-1`) keeps `MarketDataStore` and `Series` cache-friendly.
- `MarketDataView` slices historical series with `std::span<const Candle>` without copying candle vectors.
- Short-circuit `Condition` composition (`condA & condB`) avoids evaluating expensive indicators when cheap price/volume filters fail first.
- Cancellation (`RunOptions::cancel`) and timeouts (`RunOptions::maxExecutionMs`) are checked every 64 instruments with relaxed atomic loads.

---

## 19. Measured Benchmarks

Measured on this machine using `venom_scanner_benchmark.exe --quick` (C++20 Release build, 50 bars per instrument, 1 thread, median of 2 iterations):

| Benchmark | Instruments | Median (ms) | Throughput (instr/s) |
|---|---|---|---|
| Simple price filter (`close > 100`) | 50 | 0.10 | 517,598 |
| Simple price filter (`close > 100`) | 500 | 0.23 | 2,127,660 |
| Simple price filter (`close > 100`) | 2,000 | 0.96 | 2,082,032 |
| Technical indicators (`RSI + SMA + MACD`) | 50 | 0.15 | 338,295 |
| Technical indicators (`RSI + SMA + MACD`) | 500 | 0.59 | 845,594 |
| Technical indicators (`RSI + SMA + MACD`) | 2,000 | 4.66 | 429,443 |
| Complex (`RSI + MACD + ATR + BB + Volume`) | 2,000 | 9.25 | 216,214 |
| Cross-sectional (`rank(rsi(14)) <= 10`) | 2,000 | 6.76 | 295,701 |
| Fundamental (`ROE > 15 && D/E < 1`) | 2,000 | 3.19 | 626,331 |
| Incremental scanner (0% dirty, cached) | 2,000 | 3.80 | 526,122 |
| Volume surge (`volume > avg_volume(20) * 2`) | 2,000 | 1.87 | 1,068,262 |
| Composite score top-10 | 2,000 | 2.59 | 773,156 |

---

## 20. Complete Working Examples (13 Scenarios)

All examples below use pure C++ (`venom/scanner/venom_scanner.h`) with zero string expression parsing.

### Example 1: Scanning NIFTY 50 Stocks Above ₹1,000
```cpp
UniverseManager mgr;
mgr.define("NIFTY50", nifty50Symbols);
Universe nifty50 = mgr.resolve("NIFTY50", store).universe;

Scanner scanner;
auto res = ScannerBuilder{}
    .filter(Cond::gt(MarketField::Close, 1000.0))
    .run(scanner, nifty50, store);
```

### Example 2: High-Volume Intraday Breakouts
```cpp
auto res = ScannerBuilder{}
    .filter([](const ScanRow& r) {
        return r.close() > r.highest(20) && r.relative_volume(20) > 2.0;
    })
    .rank_by(MarketField::ChangePct, false)
    .run(scanner, universe, store);
```

### Example 3: Stocks Crossing Above VWAP
```cpp
auto res = ScannerBuilder{}
    .filter(Cond::cross_above("vwap", {}))
    .run(scanner, universe, store);
```

### Example 4: Unusual Relative Volume (Vectorized `UniverseFrame`)
```cpp
MarketDataView view(store);
UniverseFrame df(universe.ids(), view, scanner.indicators());
Mask unusual = df.col(MarketField::RelativeVolume) > 3.0;
std::vector<InstrumentId> hits = df.apply(unusual);
```

### Example 5: RSI Below 30 (Oversold)
```cpp
auto res = ScannerBuilder{}
    .filter([](const ScanRow& r) { return r.rsi(14) < 30.0; })
    .value("rsi14", [](const ScanRow& r) { return r.rsi(14); })
    .rank_by([](const ScanRow& r) { return r.rsi(14); }, true)
    .run(scanner, universe, store);
```

### Example 6: High ROE and Low Debt
```cpp
auto res = ScannerBuilder{}
    .filter([&](const ScanRow& r) {
        Value roe = FundamentalEngine::value(fundamentals, r.id, "roe");
        Value de  = FundamentalEngine::value(fundamentals, r.id, "debt_to_equity");
        return roe.valid && roe.number > 15.0 && de.valid && de.number < 1.0;
    })
    .run(scanner, universe, store, &fundamentals);
```

### Example 7: Undervalued Stocks with Strong Earnings Growth
```cpp
auto res = ScannerBuilder{}
    .filter([&](const ScanRow& r) {
        Value pe = FundamentalEngine::value(fundamentals, r.id, "pe", r.view);
        Value eg = FundamentalEngine::value(fundamentals, r.id, "earnings_growth");
        return pe.valid && pe.number > 0.0 && pe.number < 20.0 &&
               eg.valid && eg.number > 20.0;
    })
    .run(scanner, universe, store, &fundamentals);
```

### Example 8: High-Dividend Stocks with Sustainable Payouts
```cpp
auto res = ScannerBuilder{}
    .filter([&](const ScanRow& r) {
        Value dy     = FundamentalEngine::value(fundamentals, r.id, "dividend_yield", r.view);
        Value payout = FundamentalEngine::value(fundamentals, r.id, "payout_ratio");
        return dy.valid && dy.number > 3.0 && payout.valid && payout.number < 60.0;
    })
    .run(scanner, universe, store, &fundamentals);
```

### Example 9: Options with Unusual Volume and OI Buildup
```cpp
OptionChainStats stats = options.chainStats(underlyingId, spotPrice);
auto unusualContracts = options.scanContracts(underlyingId, [](const OptionContract& c) {
    double oiChg = (c.prevOpenInterest > 0.0)
                   ? (c.openInterest - c.prevOpenInterest) / c.prevOpenInterest
                   : 0.0;
    return c.volume > 10000.0 && oiChg > 0.25;
});
```

### Example 10: Ranking by Composite Score
```cpp
std::vector<InstrumentId> ids = universe.ids();
UniverseFrame df(ids, MarketDataView(store), scanner.indicators());
Series mom = df.change_pct();
Series rsi = df.rsi(14);
std::vector<Value> vMom(ids.size()), vRsi(ids.size());
for (std::size_t i = 0; i < ids.size(); ++i) {
    vMom[i] = Value::of(mom[i], std::isfinite(mom[i]));
    vRsi[i] = Value::of(rsi[i], std::isfinite(rsi[i]));
}
std::vector<ScoreTerm> terms = { {2.0, vMom}, {1.0, vRsi} };
auto scores = compositeScore(terms, true, false);
```

### Example 11: Multiple Scanners Simultaneously
```cpp
ScannerDefinition bullDef = ScannerBuilder{}
    .filter([](const ScanRow& r) { return r.close() > r.sma(50); }).build();
ScannerDefinition bearDef = ScannerBuilder{}
    .filter([](const ScanRow& r) { return r.close() < r.sma(50); }).build();

// Independent Scanner instances execute safely on separate threads:
Scanner s1, s2;
auto r1 = s1.run(bullDef, universe, store);
auto r2 = s2.run(bearDef, universe, store);
```

### Example 12: Live Data Incremental Supply
```cpp
IncrementalScanner inc(scanner);
auto firstRun = inc.run(def, universe, store);

// Host updates snapshot for one instrument:
store.setSnapshot(changedId, updatedSnap);
auto nextRun = inc.run(def, universe, store); // only changedId is re-evaluated
```

### Example 13: Historical Scan
```cpp
HistoricalDataset dataset;
dataset.market = std::move(store);
dataset.universe.add(startTs, universe);

HistoricalRunOptions histOpts;
histOpts.start      = startTs;
histOpts.end        = endTs;
histOpts.warmupBars = 20;

auto hist = HistoricalScanner::run(scanner, def, dataset, histOpts);
```
