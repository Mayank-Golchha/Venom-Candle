# Architecture and data model

## Layers

```
examples/main.cpp, tests/*.cpp
        │
StockDataEngine  ── request validation, stage fan-out (bounded threads), cancellation,
        │           progress events, history chunking/backfill, cache wiring, BSE fallback
        │
   ┌────┴─────────┐
NSEProvider    BSEProvider (opt-in secondary, disabled by default)
   │
HttpClient  ── retry/backoff/jitter, Retry-After, status classification, pacing,
   │           bounded concurrency, in-flight request dedup, optional response cache
IHttpTransport (CurlHttpTransport in production, fake transport in tests)
ICache (MemoryCache | SqliteCache when SQLite3 is found by CMake)
```

Pure parsing functions live in `NSEParsers.{h,cpp}` and are directly unit-testable against
saved fixtures. `StockDataEngine` never fabricates values: every scalar that can be absent is
`std::optional<T>`; numeric zero is stored only when the source explicitly returned zero.
Time series are `std::vector`. The only third-party runtime code is libcurl, zlib, optional
SQLite3 and the vendored nlohmann/json + pugixml headers/library.

## Status model (`DataStatus`)

| Value | Meaning |
|---|---|
| `NotRequested` | Toggle off, or dataset not applicable (e.g. equity quote for an index) |
| `Success` | All requested pages/attachments retrieved and parsed |
| `Partial` | Some data retrieved, but a page/attachment/chunk/row failed, a documented limit truncated output, or data was cancelled mid-way |
| `Empty` | Source answered successfully with zero records (e.g. filtered credit ratings matched none) |
| `Unavailable` | Feature/endpoint/row not available at source (404/410, no XBRL, no F&O, index not applicable) |
| `Failed` | Network/parse error, invalid payload after retries, validation error, or 5xx exhaustion |
| `RateLimited` | HTTP 429 persisted after honouring `Retry-After` |
| `AccessRestricted` | HTTP 401/403 (bot manager / terms restriction), never bypassed |

Every dataset carries `DatasetMeta { status, sourceUrl, retrievedAt (our UTC clock), dataAsOf
(source timestamp/date), lastSuccessfulAt, error, recordCount, stale, fromCache, notes }`.
`StockData::datasetSummaries()` returns 19 entries in a fixed order: quote, historical,
intraday, financials.integrated, financials.legacy, financials.xbrl, announcements,
shareholding.list, shareholding.xbrl, derivatives.quotes, derivatives.contracts,
derivatives.optionChain, corporateActions, boardMeetings, eventCalendar, annualReports,
creditRatings, insiderTrading, pledgedData. `hasAnyFailure()` is true when any requested
entry is `Partial`/`Failed`/`RateLimited`/`AccessRestricted`; `hasPartial()` when any
requested entry is `Partial`.

## Retry policy (`HttpClient`)

- Retryable: curl connect/transport errors, timeouts, 408, 425, 429, 431 and any 5xx.
- Backoff: exponential `min(maxBackoffMs, baseBackoffMs * 2^(attempt-1))` with full jitter
  (uniform `0..delay`).
- 429/503: honours `Retry-After` (seconds or HTTP-date, capped by `maxRetryAfterSeconds`) when
  present; otherwise backoff. 503 with `Retry-After` waits accordingly.
- 400/401/403/404/405/410: never retried. 401/403 set `accessRestricted`; 404/410 set
  `notFound`; providers map these to `AccessRestricted` / `Unavailable`.
- Every wait and attempt is interruptible by the shared `CancelToken`
  (`std::shared_ptr<std::atomic<bool>>`), polled in 25 ms sleep slices and passed into the
  curl progress callback. A pre-set token returns `cancelled=true` before any transport call
  or cache lookup; a handler that both sets the token and returns 5xx is reported cancelled
  without retry.
- Per-request `HttpRequest::cacheTtlSeconds`: `-1` uses `defaultCacheTtlSeconds`, `0`/`useCache
  =false` disables caching for that request.
- Counters (`transportCalls`, `cacheHits`, `retries`, `dedupWaits`) are thread-safe.

## Request flow (`StockDataEngine::fetchStock`)

1. **Validation/normalisation.** `normalizeSymbol` = upper-case of trimmed input without BOM.
   `isValidSymbol`: 1..40 chars, first char alphanumeric, remaining chars alphanumeric or
   `& _ -`, at least one alphanumeric. Exchange is trimmed/upper-cased; empty defaults to NSE;
   anything else is unsupported. Invalid symbol or exchange marks every requested dataset
   `Failed` with the validation error and makes **zero** network calls.
2. **Stage list.** Requested stages are appended in order: `quote`, `intraday`, `historical`,
   `financials`, `announcements`, `shareholding`, `derivatives`, `corporate`
   (actions/board/events/annual reports), `governance` (credit/PIT/pledges). Default equity
   requests have 7 stages (`intraday` requires `includeIntraday`; `derivatives` requires
   `includeDerivatives`). Index symbols (`NIFTY`, `BANKNIFTY`, `FINNIFTY`, `MIDCPNIFTY`,
   `NIFTYNXT50`, `INDIAVIX`, `NIFTYIT`, `NIFTY50`) always add the `derivatives` stage and
   their equity stages are no-network lambdas that mark the relevant metas `Unavailable`
   ("not applicable to index symbol X") with the usual index notes.
3. **Bounded fan-out.** A worker pool of `min(maxConcurrentDatasets, totalStages)` runs stage
   lambdas. Each stage failure is isolated; stages are joined via `std::future`, and the
   HTTP client's own semaphore (`maxConcurrentRequests`) caps transport calls globally.
4. **Progress.** Before execution a start event is emitted for the stage; after each stage
   (or unexpected exception) a finish event is emitted with `completed`/`total`,
   `dataset=stage`, and `status=toString(status)`. Callbacks are serialised with a mutex;
   callback exceptions are swallowed. The history stage additionally emits
   `FetchProgress{stage="historical-window", message="window <from>..<to>: N rows", total=0,
   completed=0}` through a `std::function<void(const std::string&)>` sub-callback. An
   unexpected exception in a stage marks still-`NotRequested` metas of that stage `Failed`
   with `unexpected exception: <what>`.
5. **History.** As below. Default `historyTo` is today in IST; `historyFrom` defaults to
   `historyTo` minus `EngineOptions::defaultHistoryYears` (2). Invalid dates fail before
   network calls. `historyFrom="earliest"` probes backwards in `historyChunkDays` windows
   (floor `1990-01-01`) and stops after `historyEmptyChunksBeforeStop` consecutive empty
   windows; stopped probes set `truncated=true`. Forward ranges are chunked into windows;
   any window returning `>= 70` candles with range > 1 day is recursively split at its mid
   date. API first, dedupe by `date|series`, sort ascending. Suspected missing weekday runs
   of ≥ 3 days in `[earliestDate, latestDate]` are backfilled from archive bhavcopy zips
   (UDIFF for dates ≥ 2024-07-08, legacy before), each candidate date fetched once, budgeted
   by `maxArchiveBackfillDates`; 404/410 = non-trading/no-file, other failures are recorded
   in `backfillFailures`/notes. Failed API windows are kept in `failedWindows`. No candle is
   ever synthesised; `source` labels API vs archive origin. Clean rows => `Success`; partial
   failures/backfill failures/budget => `Partial`; no rows and no failed windows => `Empty`;
   no rows with failures => first failure status.
6. **Financials.** Integrated-filings pagination (up to 50 pages safety limit; partial page
   failure preserves earlier pages/rows) plus legacy Quarterly and Annual listings are
   accumulated and deduplicated by `seqId`/listing identity into `FinancialData::filings`.
   Logical quarters are `(periodEnd, basis)`; revised/original rows group to one canonical
   entry via `canonicalFilings()` with `supersededBy` links, never counted as new quarters.
   The newest `financialsMaxXbrl` filings with usable XBRL URLs are downloaded and parsed
   (XML via pugixml using local names for namespace-prefixed concepts). Headline fields use
   dimension-free primary-period facts in INR; missing concepts stay `nullopt`. Reaching the
   limit sets `truncated=true`, `xbrlMeta=Partial`, and a `notes` message; per-instance parse
   failures set `xbrlFailed` and keep successful instances.
7. **Shareholding.** All listing rows kept sorted by `periodEnd` descending;
   `groupShareholdingReports` marks the canonical/latest row per period (`latestForPeriod`)
   and links superseded revisions. XBRL candidates are deduplicated by `xbrlUrl` before
   applying `shareholdingMaxXbrl` (default 8; `-1` all). Each parsed instance fills
   `totalShares`, `categories` (CategoryOfShareholdersAxis members with NumberOfShares and
   raw `pure` percentage fraction) and `summaryCategories`. Reaching the limit sets
   `truncated=true`/`xbrlMeta=Partial` with notes. Optional BSE fallback applies only to the
   listing when NSE listing is unusable and fallback is explicitly enabled with a scrip code
   (see below); BSE rows are mapping-only, no SHP XBRL.
8. **Derivatives.** Always for indices, opt-in for equities. Three calls: active F&O quotes
   (`getSymbolDerivativesData`), expiry/strike contract info, and option chain v3 for the
   requested expiry or nearest available (`type=Indices` for indices, `Equity` otherwise).
   Empty active contracts are accepted as `Success` with a note (no fabricated contracts);
   no expiry makes `chainMeta=Unavailable`; cancellation before chain makes it `Failed`.
   `optionChain.meta` mirrors `chainMeta`.
9. **Returns** a fully typed `StockData` with `requestedAt`/`completedAt` (ISO UTC) and
   `cancelled` reflecting the token at completion. Data/network errors do not throw.

## Individual category methods

`fetchQuote`, `fetchIntraday`, `fetchHistoricalPrices`, `fetchFinancials`,
`fetchAnnouncements`, `fetchShareholding`, `fetchDerivatives`, `fetchDerivativeQuotes`,
`fetchDerivativeContracts`, `fetchOptionChain`, `fetchCorporateActions`, `fetchBoardMeetings`,
`fetchEventCalendar`, `fetchAnnualReports`, `fetchCreditRatings`, `fetchInsiderTrading`,
`fetchPledgedData` and the `fetchGovernance` convenience bundle validate the symbol, reject
index symbols for equity-only datasets with `Unavailable`, and return the same typed structs
with their metadata populated. They never throw for network/data errors.

Derivatives are deliberately split: `fetchDerivativeQuotes` calls only
`getSymbolDerivativesData`, `fetchDerivativeContracts` calls only
`option-chain-contract-info`, and `fetchOptionChain` calls only `option-chain-v3` (plus a
contract-info lookup when no expiry is supplied). A caller that does not want option-chain
data never triggers an option-chain request. Governance likewise exposes
`fetchCreditRatings`, `fetchInsiderTrading` and `fetchPledgedData` individually so each route
can be called on its own. `fetchShareholding`/`fetchDerivatives`/`fetchQuote` individual entry
points pass empty BSE scrip/fallback-disabled unless the engine path with request options is
used.

## BSE fallback (opt-in)

`BSEProvider` implements only the three routes that returned usable responses during
research (`Corp_Shareholding_ng`, `AnnSubCategoryGetData`, `TabResults_PAR`). BSE was
unreliable (403 on most attempts) so `enableBseFallback=false` by default. When enabled and
`bseScripCode` is non-empty (and symbol isn't an index):

- If NSE's shareholding listing result is not usable (`status` not `Success`/`Partial`), BSE's
  shareholding route is queried; rows from `Table` are mapped to `ShareholdingReport` and the
  result becomes `Partial` with a BSE fallback note and `xbrlMeta=Unavailable`. If BSE also
  fails, the NSE status is kept and a note is appended. BSE 401/403 stays `AccessRestricted`.
- Quote fallback: no verified BSE quote route exists, so BSE never fills prices; an opt-in
  note is appended when an unusable NSE quote could have fallen back.

BSE calls set `useCache=false` on their `HttpRequest`.

## Thread-safety

- `HttpClient` is safe for concurrent use: mutex around pacing/cache/in-flight map, counting
  semaphore for concurrent transports, per-request curl easy handle (one handle per call).
- In-flight dedup: concurrent GETs for the same URL/dedupe key with caching enabled share one
  network call and a single result body; followers wake when the leader finishes.
- Cache: `MemoryCache` (TTL) or `SqliteCache` (WAL, `http_cache` table) selected by
  `EngineOptions::sqliteCachePath`. Only 2xx responses are cached. Cache hits set
  `fromCache=true` and `stale=true`; `lastSuccessfulAt` is set at parse time. If SQLite is
  unavailable and `allowCacheFallback=true`, the engine falls back to memory (reported in
  `cacheDescription()`), else the constructor throws.
- `NSEProvider` holds one `HttpClient`; `StockDataEngine` owns providers and is re-entrant for
  independent `fetchStock` calls. `FetchProgress` callbacks are serialised internally.

## Files

| File | Responsibility |
|---|---|
| `include/stockdata/DataStatus.h` | status enum, `DatasetMeta`, time helpers |
| `include/stockdata/HttpClient.h`, `src/HttpClient.cpp` | transport interface, curl transport, retries/backoff, pacing, concurrency cap, dedup, cache integration, counters |
| `include/stockdata/DataCache.h`, `src/DataCache.cpp` | memory + SQLite cache backends and factory |
| `include/stockdata/Util.h`, `src/Util.cpp` | JSON helpers, number/date/CSV parsing, text join |
| `include/stockdata/ZipReader.h`, `src/ZipReader.cpp` | minimal ZIP reader using zlib for bhavcopy archives |
| `include/stockdata/MarketData.h`, `FinancialData.h`, `CorporateData.h`, `DerivativesData.h`, `ShareholdingData.h` | typed dataset structs |
| `include/stockdata/NSEParsers.h`, `src/NSEParsers.cpp` | pure parsers for NSE payloads, bhavcopy CSV and XBRL (new/old, namespace-local names, banking taxonomy) |
| `include/stockdata/NSEProvider.h`, `src/NSEProvider.cpp` | NSE endpoint orchestration, pagination, XBRL limits, fallback, status mapping |
| `include/stockdata/BSEProvider.h`, `src/BSEProvider.cpp` | optional BSE shareholding/corporate routes (disabled by default) |
| `include/stockdata/StockData.h`, `StockDataRequest.h`, `StockData.cpp` | aggregate, request toggles, `datasetSummaries`, `canonicalFilings` |
| `include/stockdata/StockDataEngine.h`, `src/StockDataEngine.cpp` | public API, validation, bounded stage fan-out, progress, history algorithm, BSE fallback, cache wiring |
| `examples/main.cpp` | runnable CLI/demo inspecting every dataset |
| `tests/` | offline harness, fake transport, 50 tests and 29 real fixtures |
| `docs/` | endpoint inventory, architecture, dataset/limitations, setup/usage, test report, captured live runs |
| `third_party/` | vendored nlohmann/json 3.11.3 and pugixml 1.14 (see its README) |
