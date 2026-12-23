# stockdata_engine

A portable C++17 engine that acquires comprehensive Indian equity-market data into a strongly
typed `StockData` object. The primary source is NSE's public website JSON/XBRL infrastructure
(plus exchange EOD bhavcopy archives); BSE is available only as an opt-in, narrowly scoped
shareholding-listing fallback. Every dataset carries its own status, provenance, timestamps,
counts and caveats, so a partial outage never erases data that was successfully obtained.

> **Status:** research-driven implementation for NSE. All endpoints, fields and limitations
> were verified against live responses and are documented in
> [`docs/endpoint_inventory.md`](docs/endpoint_inventory.md) and
> [`docs/datasets_and_limitations.md`](docs/datasets_and_limitations.md). Read the compliance
> note below before using this against the live site.

## Quick start

```cpp
#include <iostream>
#include "stockdata/StockDataEngine.h"

using namespace stockdata;

int main() {
    StockDataEngine engine;
    StockData stock = engine.fetchStock("HDFCBANK");

    for (const DatasetSummary& summary : stock.datasetSummaries()) {
        // name, status, sourceUrl, recordCount, retrievedAt, dataAsOf, error, notes, ...
        std::cout << summary.name << ": " << toString(summary.meta.status)
                  << " (" << summary.meta.recordCount << " records)\n";
    }
    return stock.hasAnyFailure() ? 2 : 0;
}
```

Build and run the bundled CLI/example (it prints the dataset table, quote, recent history
and samples from each category; live calls happen only when you run it):

```powershell
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=g++
cmake --build build
.\build\bin\stockdata_tests.exe                 # 50 offline tests
.\build\bin\stockdata_example.exe --help
.\build\bin\stockdata_example.exe HDFCBANK
.\build\bin\stockdata_example.exe HDFCBANK --sqlite build\cache.sqlite --min-interval-ms 350
.\build\bin\stockdata_example.exe RELIANCE --intraday --from 2025-01-01 --to 2025-03-31
.\build\bin\stockdata_example.exe NIFTY --quiet # index: derivatives only
```

See [`docs/setup_and_usage.md`](docs/setup_and_usage.md) for prerequisites, all CLI flags,
C++ API examples (custom requests, progress, cancellation, individual category methods,
caching/linking) and troubleshooting.

## What is fetched

`fetchStock()` defaults to the complete equity profile. Index symbols are detected
automatically and fetch derivatives only. Each row below is a typed dataset with its own
`DatasetMeta`.

| Dataset (name in `datasetSummaries()`) | Default | Stored as | Notes |
|---|---|---|---|
| `quote` | yes | `QuoteSnapshot` | Live equity quote/metadata; all numerics `std::optional`; explicit source zeros preserved. Not applicable to indices. |
| `historical` | yes | `HistoricalPrices` | EOD OHLCV/delivery; default look-back 2 years; complete-window chunking of NSE's 70-row-capped history API; EOD bhavcopy archive backfill for suspected gaps. |
| `intraday` | **no** (`includeIntraday=false`) | `IntradaySeries` | Current/last session 1-day chart only (primary endpoint + alternate on failure). |
| `financials.integrated`, `financials.legacy`, `financials.xbrl` | yes | `FinancialData` | Integrated filings + legacy quarterly/annual listings, merged/deduplicated; XBRL instances parsed for latest 24 filings by default (`financialsMaxXbrl=-1` for all). Revised filings linked to the same logical period. |
| `announcements` | yes | `Announcements` | Corporate announcements with `seqId` dedupe and optional date filters. |
| `shareholding.list`, `shareholding.xbrl` | yes | `ShareholdingData` | Quarterly shareholding listing rows with canonical/revised grouping; SHP XBRL categories parsed for latest 8 reports by default (`shareholdingMaxXbrl=-1` for all). |
| `derivatives.quotes`, `derivatives.contracts`, `derivatives.optionChain` | no for equities; **always** for indices | `DerivativesData` | Active F&O contracts, expiries/strikes and nearest-expiry (or requested expiry) option chain via v3. |
| `corporateActions`, `boardMeetings`, `eventCalendar`, `annualReports` | yes | typed vectors | Recent corporate actions/board meetings (source returns 20), event calendar history, annual-report links (PDFs not parsed). |
| `creditRatings`, `insiderTrading`, `pledgedData` | yes | typed vectors | Credit rating route is not symbol-filtered server-side: the engine obtains company identity (`getMetaData`) and filters by ISIN/company/symbol; PIT and pledge data. |

Index symbols (`NIFTY`, `BANKNIFTY`, `FINNIFTY`, `MIDCPNIFTY`, `NIFTYNXT50`, `INDIAVIX`,
`NIFTYIT`, `NIFTY50`) fetch derivatives only; equity-only datasets are marked `Unavailable`.

### Fetch only what you need

Every dataset can be fetched directly without calling `fetchStock()`, and derivatives can be
split so option-chain data is never requested unless you ask for it:

```cpp
StockDataEngine engine;

// No derivatives / option chain involved:
FinancialData fin = engine.fetchFinancials("HDFCBANK");
ShareholdingData shp = engine.fetchShareholding("HDFCBANK");
Announcements news = engine.fetchAnnouncements("HDFCBANK");

// Derivatives pieces are independent:
DerivativeQuotes fut = engine.fetchDerivativeQuotes("HDFCBANK");        // active F&O quotes only
DerivativeContracts exp = engine.fetchDerivativeContracts("NIFTY");    // expiries + strikes only

// Option chain only when explicitly requested. An explicit expiry costs one request;
// leaving expiry empty first resolves the nearest expiry via contract info.
OptionChain chain = engine.fetchOptionChain("NIFTY", "29-Dec-2026");
OptionChain nearest = engine.fetchOptionChain("NIFTY");
```

The same pattern applies to governance: `fetchCreditRatings()`, `fetchInsiderTrading()` and
`fetchPledgedData()` are independent; `fetchGovernance()` is only a convenience bundle.
See [`docs/setup_and_usage.md`](docs/setup_and_usage.md#individual-category-methods) for the full
list.

## Status and data model

`DataStatus` is one of `NotRequested`, `Success`, `Partial`, `Empty`, `Unavailable`, `Failed`,
`RateLimited`, `AccessRestricted`. Every `DatasetMeta` records `status`, `sourceUrl`,
`retrievedAt` (our UTC clock), `dataAsOf` (source timestamp), `lastSuccessfulAt`, `error`,
`recordCount`, `stale`, `fromCache` and free-form `notes`.

- No value is fabricated. Missing scalars are `std::nullopt`; an explicit source `0` stays
  `0.0`. Series are `std::vector`; empty is never confused with zero.
- Financial XBRL values are stored in **INR** (not crore) and EPS in **INR per share**. For
  display the CLI converts to crore and says so.
- Shareholding XBRL `percentage` is stored as the reported `pure` fraction (0.0126 = 1.26%),
  not multiplied.
- `truncated=true` + `Partial` is used when a documented XBRL download limit is reached; see
  `notes`. Individual XBRL parse failures also produce `Partial`.
- Caching is opt-in per `EngineOptions::enableCache` (on by default in `StockDataEngine`).
  Only 2xx responses are cached; cached results set `fromCache=true` and `stale=true`.
- The engine does **not** bypass authentication, CAPTCHAs, 401/403 restrictions or rate limits.

Detailed field lists, units, truncation rules and limitations are in
[`docs/datasets_and_limitations.md`](docs/datasets_and_limitations.md).

## Resilience and concurrency

`HttpClient` enforces connect/request timeouts, bounded concurrency, request-start pacing,
per-URL in-flight de-duplication, optional response caching (memory or SQLite) and bounded
retries with exponential backoff + full jitter for transient errors, 408, 425, 429 and 5xx.
`Retry-After` is honoured on 429 and 503; it is parsed in seconds or HTTP-date form. 400, 401,
403, 404, 405 and 410 are never retried; 401/403 become `AccessRestricted`. Every wait and
request checks a `CancelToken`. `fetchStock()` runs dataset stages on a bounded worker pool,
isolates category failures and emits progress events.

## Verification actually executed

### Offline test suite

```
$ build\bin\stockdata_tests.exe
Running 50 test cases (offline)
...
Tests: 50 | failed: 0 | check assertions: 2547 | failed assertions: 0 | elapsed: 579 ms
```

A clean out-of-tree build in `build_verify` also passed with 50 tests, 2,547 assertions and
zero compiler warnings; `ctest --test-dir build_verify --output-on-failure` reported
`1/1 Test #1: stockdata_tests ... Passed 0.36 sec` (total test time 0.37 sec). All tests use an in-memory fake transport
and saved real fixtures plus synthetic edge cases; no test makes a network call. Coverage
details and environment are in [`docs/test_report.md`](docs/test_report.md).

### Live runs on 2026-12-23 (IST)

Executed with the compiled `stockdata_example` (SQLite cache, 350 ms minimum request spacing,
`--quiet`) against the real endpoints. Full captured console output is in
[`docs/live_runs/`](docs/live_runs/). These are point-in-time snapshots, not investment data.

| Symbol | Quote last (as run) | EOD candles (2y default) | Integrated / Legacy / XBRL filings | Announcements | Shareholding list / XBRL | Corporate / Governance | Result |
|---|---|---:|---|---:|---|---|---|
| `HDFCBANK` | 861.00 | 503 (2024-12-23..2026-12-22) | 14 / 137 / 24 parsed (of 64) | 2,377 | 46 / 8 parsed (of 37) | 20/20/72/18; credit `Empty` (0 of 707 matched), PIT 20, pledge 1 | `Partial` due to XBRL default limits; warm-cache rerun (`1` call + `59` hits) |
| `RELIANCE` | 1,227.10 | 508 | 14 / 169 / 24 (of 67) | 3,394 | 48 / 8 (of 39) | 20/20/66/17; credit `Empty`, PIT 20, pledge 1 | `Partial` due to XBRL limits; 60 calls |
| `TCS` | 2,498.20 | 500 | 14 / 204 / 24 (of 66) | 3,398 | 45 / 8 (of 36) | 20/20/72/17; credit `Empty`, PIT 20, pledge 1 | `Partial` due to XBRL limits; 60 calls |
| `INFY` | 1,104.50 | 506 | 14 / 178 / 24 (of 66) | 2,962 | 48 / 8 (of 39) | 20/20/67/17; credit `Empty`, PIT 20, pledge 1 | `Partial` due to XBRL limits; 60 calls |
| `NIFTY` | — (index) | — | — | — | — | — | Derivatives only: 1,009 contract quotes, 18 expiries, 315 strikes, 191 option-chain rows (expiry 29-Dec-2026, underlying 25,430.35); `Success`, exit 0 |

Notes on those runs:

- The four equity runs exited with code 2 by design because `financials.xbrl` and
  `shareholding.xbrl` are `Partial` when the default limits (24 filings / 8 SHP reports) are
  reached; no HTTP failures occurred (`retries=0`, all other datasets `Success` or `Empty`).
- `HDFCBANK` was re-run against a warm SQLite cache (`transportCalls=1 cacheHits=59`); the
  other equity runs were cold (`transportCalls=60 cacheHits=0`). NIFTY's final run reused one
  cached contract-info response (`transportCalls=2 cacheHits=1`).
- No live run used `--fin-xbrl -1` or `--shp-xbrl -1` because that would have issued over a
  hundred extra archive downloads per symbol.

## Compliance and responsible use

NSE's website APIs are undocumented routes used by the NSE website itself; they are not a
licensed data feed. The NSE Terms of Use (page checked 15 Dec 2026, after probing) prohibit
systematic automated collection, scraping, caching, redistribution or commercial exploitation
of NSE website content without written permission. `robots.txt` allows crawling, but that
does not override the Terms. This code is provided as an engineering reference that respects
rate limits, never bypasses 401/403 controls and reports restrictions honestly. For
production or commercial market data, use an authorised NSE data vendor/licensed feed. BSE
responses were unreliable (mostly 403) and BSE support is disabled by default.

## Documentation map

- [`docs/architecture.md`](docs/architecture.md) — layers, request flow, status/retry model, files.
- [`docs/endpoint_inventory.md`](docs/endpoint_inventory.md) — every probed endpoint, payload shape, units and what failed.
- [`docs/datasets_and_limitations.md`](docs/datasets_and_limitations.md) — typed fields, units, defaults, truncation, missing data and limitations.
- [`docs/setup_and_usage.md`](docs/setup_and_usage.md) — build prerequisites, CMake options, CLI flags, C++ API, caching, troubleshooting.
- [`docs/test_report.md`](docs/test_report.md) — actual executed test results and what each test covers.
- [`docs/live_runs/`](docs/live_runs/) — captured live run outputs for HDFCBANK, RELIANCE, TCS, INFY, NIFTY.
- [`third_party/README.md`](third_party/README.md) — vendored dependencies and licenses.
