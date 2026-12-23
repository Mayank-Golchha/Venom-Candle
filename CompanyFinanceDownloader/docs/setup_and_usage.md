# Setup, build and usage

## 1. Prerequisites

- C++17 compiler with standard library threading support (tested with MSYS2 UCRT64 `g++ 16.2.0`
  on Windows; the code uses portable C++17 + libcurl + zlib + optional SQLite3 + vendored
  pugixml/nlohmann-json).
- CMake >= 3.16, Ninja (or another generator), `pkg-config`.
- `libcurl` development files and `zlib` development files.
- Optional: SQLite3 development files for a persistent HTTP cache. Without SQLite3 the engine
  builds and uses the in-memory cache; `STOCKDATA_HAVE_SQLITE` is defined only when SQLite3 is
  found and the option is enabled.

Only the MSYS2 UCRT64 build/test commands below were actually executed for this delivery. The
source avoids platform-specific networking/filesystem/threading APIs (only `gmtime_s` /
`gmtime_r` differ in `DataStatus.h`), so Linux/macOS should build with the same CMake flow.

### Windows (MSYS2 UCRT64)

```powershell
# One-time package installation (UCRT64 shell)
pacman -S --needed mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-cmake `
  mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf `
  mingw-w64-ucrt-x86_64-curl mingw-w64-ucrt-x86_64-zlib mingw-w64-ucrt-x86_64-sqlite3

# Make the toolchain visible in a normal PowerShell session
$env:PATH = "C:\msys64\ucrt64\bin;" + $env:PATH
```

### Debian/Ubuntu (expected equivalent, not executed here)

```bash
sudo apt-get install build-essential cmake ninja-build pkg-config \
  libcurl4-openssl-dev zlib1g-dev libsqlite3-dev
```

### macOS (expected equivalent, not executed here)

```bash
brew install cmake ninja pkg-config curl sqlite
```

## 2. Configure, build and test

```powershell
# From the project root (D:\Project\quant\nse_historical in this workspace)
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=g++
cmake --build build
```

Outputs:

- `build/lib/libstockdata.a` (static library target `stockdata`)
- `build/bin/stockdata_example.exe` (CLI/demo)
- `build/bin/stockdata_tests.exe` (offline test runner)

The CMake `stockdata` target uses `-Wall -Wextra` on non-MSVC compilers (`/W4 /utf-8` on
MSVC), and compiled cleanly with zero warnings under the tested toolchain.

Run tests:

```powershell
.\build\bin\stockdata_tests.exe
# or, since enable_testing() is registered:
ctest --test-dir build --output-on-failure
```

Expected current result: 50 tests, 2547 check assertions, 0 failures. See
[`test_report.md`](test_report.md). The tests are fully offline (fake transport + fixtures).

### CMake options

| Option | Default | Effect |
|---|---|---|
| `STOCKDATA_BUILD_TESTS` | `ON` | Builds `stockdata_tests` and registers CTest test `stockdata_tests`. |
| `STOCKDATA_BUILD_EXAMPLES` | `ON` | Builds `stockdata_example`. |
| `STOCKDATA_ENABLE_SQLITE_CACHE` | `ON` | Detects `sqlite3` via pkg-config; when found defines `STOCKDATA_HAVE_SQLITE=1` and links it publicly. When off/not found, memory cache only. |

`CMAKE_BUILD_TYPE` defaults to `Release` when not set (single-config generators).

## 3. Using the example / CLI

```powershell
.\build\bin\stockdata_example.exe --help
.\build\bin\stockdata_example.exe HDFCBANK
```

Default run: fetches the full equity profile (no derivatives, no intraday) with the engine's
default 2-year history window, memory cache, 250 ms minimum spacing, up to 4 concurrent
datasets, and prints:

1. engine/cache/BSE-fallback configuration and a warning that live HTTP requests will be made;
2. `[progress]` events (unless `--quiet`);
3. header (timestamps, `hasAnyFailure`, `hasPartial`) and HTTP counters;
4. a 19-row dataset table with status, `recordCount`, cache/stale flags, timestamps,
   `sourceUrl`, `notes` and `error`;
5. detail sections for quote, history, intraday, financial results, shareholding, derivatives
   and sample rows from announcements/actions/board meetings/credit ratings.

Example invocations:

```powershell
# Use a persistent SQLite cache and polite spacing
.\build\bin\stockdata_example.exe RELIANCE --sqlite build\live_cache.sqlite --min-interval-ms 350 --quiet

# Custom history window, current-session intraday chart, F&O for an equity with a chosen expiry
.\build\bin\stockdata_example.exe HDFCBANK --intraday --derivatives --expiry 29-Dec-2026 `
  --from 2025-01-01 --to 2025-03-31

# Index symbol: automatically derivatives-only even without --derivatives
.\build\bin\stockdata_example.exe NIFTY --quiet

# Limit XBRL downloads (defaults shown) or request all (-1 can cause many requests)
.\build\bin\stockdata_example.exe TCS --fin-xbrl 8 --shp-xbrl 4
```

### CLI options

| Option | Meaning |
|---|---|
| `--symbol <SYM>` (or positional `<SYM>`) | Symbol to fetch. Required. |
| `--exchange <EX>` | Exchange; only `NSE` is supported (default `NSE`). |
| `--series <SERIES>` | Quote series (default `EQ`). |
| `--from <date>` | `historyFrom`: `YYYY-MM-DD`, `DD-MM-YYYY`, `DD-MMM-YYYY`, `DD/MM/YYYY`, or `earliest` (default: 2 years). |
| `--to <date>` | `historyTo` (default: today IST). |
| `--intraday` | Sets `includeIntraday=true` (current/last session 1-day chart). |
| `--derivatives` | Sets `includeDerivatives=true` (equities only; indices always include derivatives). |
| `--expiry <date>` | Option expiry: `DD-MMM-YYYY`, `DD-MM-YYYY` or `YYYY-MM-DD`; default nearest expiry. |
| `--fin-xbrl <n>` | `financialsMaxXbrl` (default 24; `-1` = all available). |
| `--shp-xbrl <n>` | `shareholdingMaxXbrl` (default 8; `-1` = all available). |
| `--allow-bse <scrip>` | Sets `bseScripCode` and enables `EngineOptions::enableBseFallback` for this run (shareholding-listing fallback only; see limitations). |
| `--no-quote` | `includeQuote=false`. |
| `--no-history` | `includeHistoricalPrices=false`. |
| `--no-financials` | `includeFinancials=false`. |
| `--no-announcements` | `includeAnnouncements=false`. |
| `--no-shareholding` | `includeShareholding=false`. |
| `--no-corporate` | `includeCorporateActions=false` (actions, board meetings, event calendar, annual reports). |
| `--no-governance` | `includeGovernance=false` (credit ratings, insider trading, pledged shares). |
| `--sqlite <path>` | Use `SqliteCache` at `<path>` when SQLite is available (otherwise fallback to memory; see `cacheDescription`). |
| `--no-cache` | Disable HTTP caching for this run. |
| `--max-concurrency <n>` | `EngineOptions::maxConcurrentDatasets` (default 4). |
| `--min-interval-ms <n>` | `HttpClientOptions::minRequestIntervalMs` (default 250 in the CLI). |
| `--quiet` | Suppress progress events (dataset table is still printed). |
| `--help` / `-h` | Usage. |

CLI exit codes: `0` = no dataset ended `Partial`/`Failed`/`RateLimited`/`AccessRestricted`
(note: `Empty` and `Unavailable` are not failures; index `NIFTY` exits 0); `2` = at least
one failure/partial result (inspect the table; with default XBRL limits, equity runs
legitimately exit 2 because `financials.xbrl`/`shareholding.xbrl` are `Partial` truncation
flags); `1` = usage or fatal initialization error. Note that `Empty` for `creditRatings` in the
live reference runs is not an error.

The CLI's `--quiet` mode does not disable the live-network warning lines; for machine-readable
output you would use the C++ API directly with `datasetSummaries()`.

## 4. Programmatic C++ API

### Minimal

```cpp
#include "stockdata/StockDataEngine.h"

using namespace stockdata;

StockDataEngine engine;                          // memory cache on, BSE fallback off
StockData stock = engine.fetchStock("HDFCBANK"); // default equity profile

for (const DatasetSummary& s : stock.datasetSummaries()) {
    // s.name, s.meta.status, s.meta.sourceUrl, s.meta.recordCount, s.meta.notes, ...
    if (s.meta.status == DataStatus::Failed || s.meta.status == DataStatus::Partial ||
        s.meta.status == DataStatus::RateLimited || s.meta.status == DataStatus::AccessRestricted) {
        // inspect s.meta.error / s.meta.notes; other datasets remain usable
    }
}
```

### Custom request, engine options, cache and pacing

```cpp
EngineOptions options;
options.enableCache = true;
options.sqliteCachePath = "build/my_cache.sqlite"; // used only if SQLite was found
options.allowCacheFallback = true;                 // false -> throw if SQLite unavailable
options.maxConcurrentDatasets = 3;
options.historyChunkDays = 55;
options.defaultHistoryYears = 2;
options.enableArchiveBackfill = true;
options.maxArchiveBackfillDates = 120;
options.enableBseFallback = false;
options.http.minRequestIntervalMs = 350;           // politeness between request starts
options.http.maxConcurrentRequests = 3;            // global transport cap
options.http.connectTimeoutMs = 5000;
options.http.requestTimeoutMs = 20000;
options.http.maxRetries = 3;
options.http.baseBackoffMs = 400;
options.http.maxBackoffMs = 8000;
options.http.maxRetryAfterSeconds = 30;

StockDataEngine engine(options);
// engine.cacheDescription() is "disabled", "memory", "sqlite:<path>",
// or "memory (SQLite cache unavailable: <err>)".

StockDataRequest req;
req.symbol = "RELIANCE";
req.series = "EQ";
req.includeQuote = true;
req.includeIntraday = true;             // default false
req.includeHistoricalPrices = true;
req.historyFrom = "2025-01-01";         // or "earliest"; empty -> default 2 years
req.historyTo = "2025-03-31";
req.archiveBackfill = true;
req.includeFinancials = true;
req.financialsMaxXbrl = 8;              // -1 = all available
req.includeAnnouncements = true;
req.announcementsFrom = "01-01-2026";   // optional; DD-MM-YYYY or YYYY-MM-DD
req.announcementsTo = "31-03-2026";
req.includeShareholding = true;
req.shareholdingMaxXbrl = 4;            // -1 = all available
req.includeDerivatives = true;          // default false; indices always fetch derivatives
req.derivativeExpiry = "29-Dec-2026";   // empty -> nearest expiry
req.includeCorporateActions = true;     // actions, board meetings, event calendar, annual reports
req.includeGovernance = true;           // credit ratings, PIT, pledged shares
req.bseScripCode = "500325";            // only used when EngineOptions::enableBseFallback=true

StockData stock = engine.fetchStock(req);
```

`StockDataRequest::forSymbol("INFY")` constructs a default request. `StockData::request` and
`StockData::symbol`/`exchange` echo the normalised request; `requestedAt`/`completedAt` are
ISO-8601 UTC strings; `cancelled` is true if cancellation was observed.

### Progress and cancellation

```cpp
CancelToken cancel = makeCancelToken(); // std::shared_ptr<std::atomic<bool>>
ProgressCallback progress = [](const FetchProgress& p) {
    // main stages: p.stage ("quote", "intraday", "historical", "financials", "announcements",
    //   "shareholding", "derivatives", "corporate", "governance"), p.message ("started",
    //   "finished", "exception"), p.completed / p.total stages finished, p.dataset, p.status.
    // history sub-progress: p.stage == "historical-window", p.message e.g.
    //   "window 2024-07-01..2024-07-05: 5 rows", total == 0, completed == 0.
};

StockData stock = engine.fetchStock(req, cancel, progress);

// From another thread:
cancel->store(true); // in-flight sleep/transfer/call checks observe this
```

Callbacks may be invoked from worker threads once per stage/sub-progress event; keep them
thread-safe and non-blocking. Callback exceptions are swallowed. A pre-set cancel token
returns `cancelled=true` and statuses as cancelled/failed without (further) network work.
History-window sub-progress uses a `std::function<void(const std::string&)>` internally; the
`FetchProgress` overload surfaces it as stage `historical-window`.

### Individual category methods

Each returns the typed category and fills its `meta`; they never throw for network/data
errors. Inspect `meta.status` and data size. Index symbols return `Unavailable` for equity
categories.

```cpp
QuoteSnapshot q = engine.fetchQuote("HDFCBANK", cancel);
IntradaySeries intra = engine.fetchIntraday("HDFCBANK", cancel);
HistoricalPrices h = engine.fetchHistoricalPrices("HDFCBANK", cancel);
HistoricalPrices h2 = engine.fetchHistoricalPrices("HDFCBANK", "2025-01-01", "2025-03-31",
                                                   /*archiveBackfill=*/true, cancel);
FinancialData f = engine.fetchFinancials("HDFCBANK", cancel);
FinancialData f2 = engine.fetchFinancials("HDFCBANK", /*maxXbrl=*/8, cancel);
Announcements a = engine.fetchAnnouncements("HDFCBANK", cancel);
ShareholdingData s = engine.fetchShareholding("HDFCBANK", cancel);
ShareholdingData s2 = engine.fetchShareholding("HDFCBANK", /*shareholdingMaxXbrl=*/4, cancel);
// Derivatives pieces are independent; option chain is never fetched unless requested:
DerivativeQuotes dq = engine.fetchDerivativeQuotes("HDFCBANK", cancel);        // active F&O quotes only
DerivativeContracts dc = engine.fetchDerivativeContracts("NIFTY", cancel);    // expiries + strikes only
OptionChain oc = engine.fetchOptionChain("NIFTY", "29-Dec-2026", cancel);     // option chain only, explicit expiry
OptionChain nearest = engine.fetchOptionChain("NIFTY", cancel);               // resolves nearest expiry first
// Bundle convenience (all three derivative pieces, including option chain):
DerivativesData d = engine.fetchDerivatives("NIFTY", cancel);
DerivativesData d2 = engine.fetchDerivatives("HDFCBANK", "29-Dec-2026", cancel);
CorporateActions ca = engine.fetchCorporateActions("HDFCBANK", cancel);
BoardMeetings bm = engine.fetchBoardMeetings("HDFCBANK", cancel);
EventCalendar ev = engine.fetchEventCalendar("HDFCBANK", cancel);
AnnualReports ar = engine.fetchAnnualReports("HDFCBANK", cancel);
// Governance datasets can be called individually or as a convenience bundle:
CreditRatings cr = engine.fetchCreditRatings("HDFCBANK", cancel);
InsiderTrading pit = engine.fetchInsiderTrading("HDFCBANK", cancel);
PledgedData pledge = engine.fetchPledgedData("HDFCBANK", cancel);
GovernanceData g = engine.fetchGovernance("HDFCBANK", cancel); // creditRatings + insiderTrading + pledgedData
```

`fetchDerivativeQuotes` makes one request (contract quotes only). `fetchDerivativeContracts`
makes one request (expiries/strikes only). `fetchOptionChain` with an explicit expiry makes
one request to the option-chain endpoint; with an empty expiry it first fetches contract info
to choose the nearest expiry and then fetches the chain. If you never want option-chain data,
call `fetchDerivativeQuotes` / `fetchDerivativeContracts` (or `fetchStock` with
`includeDerivatives=false`) and no option-chain request is made. Governance datasets are
similarly exposed individually via `fetchCreditRatings`, `fetchInsiderTrading` and
`fetchPledgedData`.

`fetchGovernance` returns a `GovernanceData` bundle with the three governance datasets.
`engine.httpClient().counters()` exposes `transportCalls`, `cacheHits`, `retries`,
`dedupWaits` for diagnostics; `engine.nseProvider()` / `engine.bseProvider()` / `options()`
are also available for advanced use.

### Working with financial statements and shareholding

```cpp
// Latest filing per logical (periodEnd, basis); superseded originals are excluded here.
std::vector<const FinancialStatement*> latest = canonicalFilings(stock.financials);
for (const FinancialStatement* s : latest) {
    // s->periodEnd, s->basis ("Consolidated"/"Standalone"), s->filingNature,
    // s->broadcastAt / filedAt / revisedAt, s->revenue / netProfit (INR, optional),
    // s->xbrlParsed, s->parseNote, s->headlineIsCumulative, s->supersededBy
}

// Every listing row (including superseded revisions) stays in stock.financials.filings.
for (const ShareholdingReport& r : stock.shareholding.reports) {
    // r.periodEnd, r.recordId, r.latestForPeriod, r.supersededByRecordId, r.revised,
    // r.totalShares, r.categories, r.summaryCategories, r.xbrlParsed
}
```

### Caching behaviour

- `EngineOptions::enableCache` (default true) installs a cache on the internal `HttpClient`.
  `sqliteCachePath` selects SQLite when available; otherwise in-memory TTL cache. Set
  `allowCacheFallback=false` to make a SQLite initialization failure throw
  `std::runtime_error("SQLite cache unavailable at '<path>': <err>")`.
- Only 2xx responses are stored. A cache hit sets `fromCache=true` and `stale=true` on the
  parsed dataset metadata; `lastSuccessfulAt` is still set to the current retrieval time.
- Per-endpoint TTLs (seconds): quote 30; intraday 60; announcements 600; static corporate
  listings 3600; listing/PIT/pledge/credit-rating routes 1800; XBRL 86400; archive bhavcopy
  7 days; symbol metadata 86400. BSE provider calls bypass the cache.
- The HTTP cache is keyed by URL (dedupe key defaults to URL). In-flight dedup shares a
  single network call for concurrent identical requests while caching is enabled.

### Embedding in another CMake project

The project exposes a normal static library target `stockdata` (and helper
`stockdata_pugixml` linked privately) with public include directories and transitive
dependencies:

```cmake
add_subdirectory(path/to/nse_historical)   # or build separately and link libstockdata.a
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE stockdata)
# PUBLIC deps propagate: PkgConfig::CURL, PkgConfig::ZLIB, Threads, and
# PkgConfig::SQLITE3 + STOCKDATA_HAVE_SQLITE=1 when SQLite was detected.
```

`PUBLIC` include dirs cover `include/` and `third_party/` (nlohmann/json and pugixml are
vendored there). There is currently no `install()`/`export()` target; use `add_subdirectory`
or consume the built static library with the same dependency list. The parent project needs
pkg-config and the development packages listed above.

## 5. Politeness and live-use guidance

- The library default pacing is `minRequestIntervalMs=250` (with up to 4 concurrent transport
  calls). The live examples here used `--min-interval-ms 350` and one symbol at a time.
- `EngineOptions::historyWindowPauseMs` adds a pause after each history API window when set
  (default 0, in addition to the HTTP client's request-start spacing).
- Default XBRL limits (24 financial filings, 8 SHP reports) keep a cold equity fetch around
  60 HTTP calls and ~20 seconds with 350 ms spacing. `-1` downloads every XBRL instance and
  can add ~100 large downloads per symbol.
- Prefer SQLite caching across runs to avoid repeating unchanged downloads.
- Never retry around 401/403 restrictions, spoof authentication, or scrape aggressively; the
  terms-of-use caveat in the README applies to every caller.

## 6. Troubleshooting

| Symptom | Meaning / action |
|---|---|
| Symbol/exchange validation error, zero calls | `Failed` on every requested dataset. Use a valid NSE symbol (`[A-Za-z0-9&_-]`, 1-40 chars) and `exchange="NSE"`. |
| `AccessRestricted` | HTTP 401/403; engine deliberately does not bypass it. Reduce request rate, wait and retry later, or use an authorised data source. |
| `RateLimited` | HTTP 429 persisted after retries and `Retry-After`. Back off and retry later; cache results. |
| `Unavailable` | Endpoint/file/feature not available at source (404/410, no XBRL, no F&O, or dataset not applicable to an index). Check `notes`/`error`/`sourceUrl`. |
| `Partial` with `parsed N of M ... (limit reached)` | Configured XBRL limit was reached. This is intentional; raise the limit (or use `-1`) if you accept the extra network traffic, or accept truncation (all XBRL already parsed is kept). |
| `Partial` on history with `failedWindows` | Some API windows/chunks failed; successful candles are kept. See `failedWindows`, `suspectedMissingSessions`, `notes`. |
| `Empty` on credit ratings | Route is not symbol-filtered; identity was resolved and no row matched this issuer in the returned global list. Not an HTTP error. |
| `sqliteCachePath` ignored / memory cache | SQLite3 was not found at build time or the path/directory is invalid. `cacheDescription()` reports the reason (e.g. `memory (SQLite cache unavailable: ...)`). Create the parent directory or rebuild with SQLite3. |
| History stops early / returns fewer days than expected | Check `truncated`, `failedWindows`, `suspectedMissingSessions`, `apiWindowsRequested`/`apiWindowsFailed`. The API cap/validation and archive availability are documented in `datasets_and_limitations.md`. |
| C++ build error finding curl/zlib/sqlite | Ensure `pkg-config` is installed and can locate `libcurl`, `zlib`, and optionally `sqlite3` on `PKG_CONFIG_PATH` (UCRT64 toolchain packages provide the `.pc` files). |
