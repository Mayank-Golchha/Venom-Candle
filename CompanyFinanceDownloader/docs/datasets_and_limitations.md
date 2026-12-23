# Datasets, fields, units and limitations

This document describes what the engine stores for each dataset, the units and raw-value
policy, how statuses are assigned, and what is deliberately not implemented. Endpoint
inventory / probe evidence lives in [`endpoint_inventory.md`](endpoint_inventory.md).

## Cross-cutting rules

- **No invented data.** Every scalar that the source can omit is `std::optional<T>`; explicit
  source zeros are stored as `0.0` (they are not rewritten to `nullopt`), and missing values
  are never rewritten to `0`. Time series are `std::vector`.
- **Metadata per dataset.** Every `DatasetMeta` contains `status` (`DataStatus`),
  `sourceUrl`, `retrievedAt` (ISO-8601 UTC from this process), `dataAsOf` (source-reported
  timestamp/date when available), `lastSuccessfulAt`, `error`, `recordCount`, `stale`,
  `fromCache`, and `notes`.
- **Raw timestamps and units are preserved.** Dates that only need sorting are normalised to
  ISO (`YYYY-MM-DD`) while the original broadcast/filing/revised timestamps remain as strings
  in their own fields. Money is in INR unless explicitly stated. Two source-specific unit
  traps: financial XBRL values are in rupees (not crore), and SHP XBRL percentages are pure
  fractions (not multiplied by 100).
- **Per-dataset isolation.** In `fetchStock` a failure in one stage never clears another
  stage's data; each stage has its own status. `datasetSummaries()` exposes 19 entries in a
  fixed order (with those three-way sub-meta datasets expanded: `financials.*`,
  `shareholding.*`, `derivatives.*`).

### Status meanings

| Status | Meaning in this engine |
|---|---|
| `NotRequested` | Toggle off, or not fetched by this call. |
| `Success` | Requested source(s) retrieved and parsed; if a collection is empty it is reported as `Success` with `recordCount=0` only where the source semantics make that useful (most parsers use `Empty`). |
| `Partial` | Some data retrieved but part failed, was truncated by a configured limit, cancelled mid-way, or contained malformed rows. Check `notes`, `error`, `truncated`, and per-item flags. |
| `Empty` | Source answered successfully with zero matching records (e.g. no credit rating rows matched this issuer). |
| `Unavailable` | Endpoint/feature/file not available at source (404/410, no XBRL link, no F&O contracts, dataset not applicable to an index symbol). |
| `Failed` | Network/parse/validation/5xx-exhaustion failure, or invalid request. |
| `RateLimited` | HTTP 429 persisted after retries and any `Retry-After` wait. |
| `AccessRestricted` | HTTP 401/403. The engine never attempts to bypass restrictions. |

`StockData::hasAnyFailure()` is `true` when any requested dataset is `Partial`, `Failed`,
`RateLimited` or `AccessRestricted` (note: `Empty` and `Unavailable` are not failures);
`hasPartial()` is true when any requested dataset is `Partial`.

### Symbol validation and exchange

`normalizeSymbol` trims whitespace/BOM and upper-cases. Valid symbols are 1-40 characters,
start with an alphanumeric character and contain only alphanumerics or `&`, `_`, `-`, with at
least one alphanumeric. `StockDataRequest::exchange` defaults to `NSE`; any other exchange
(case-insensitive, trimmed) fails validation. Invalid symbols/exchanges perform **zero**
network calls and mark every requested dataset `Failed` with the validation error.

### Index symbols

`NSEProvider::isIndexSymbol` recognises `NIFTY`, `BANKNIFTY`, `FINNIFTY`, `MIDCPNIFTY`,
`NIFTYNXT50`, `INDIAVIX`, `NIFTYIT`, `NIFTY50` (upper-case/trimmed). `fetchStock` fetches
**only derivatives** for these symbols even when `includeDerivatives=false`. Every equity
dataset (`quote`, `intraday`, `historical`, financials, announcements, shareholding,
corporate, governance) becomes `Unavailable` with notes explaining that index
history/quote routes are not implemented and that the dataset is not applicable to index
symbol `X`. Calling an individual equity category method for an index returns `Unavailable`
as well. `fetchDerivatives` also marks non-derivative fields accordingly.

## 1. Quote (`StockData::quote`, `QuoteSnapshot`)

Source: `/api/NextApi/apiClient/GetQuoteApi?functionName=getSymbolData&marketType=N&series=EQ&symbol=...`
(equity only). `dataAsOf` is the source's `lastUpdateTime`.

Stored identity/classification fields include `symbol`, `series`, `exchange`, `companyName`,
`isin`, `identifier`, `marketType`, `listingDate`, `basicIndustry`, `macroSector`, `sector`,
`industryInfo`, `indexMembership`, `symbolStatus`, `listingStatus`, `priceBand`,
`yearHighDate`, `yearLowDate`, `lastUpdateTime`.

Numeric `std::optional<double>` fields: `lastPrice`, `previousClose`, `open`, `dayHigh`,
`dayLow`, `averagePrice`, `vwap`, `change`, `pChange`, `basePrice`, `yearHigh`, `yearLow`,
`upperBand`, `lowerBand`, `tickSize`, `issuedSize`, `faceValue`, `totalMarketCap` (INR),
`freeFloatMarketCap` (INR), `totalTradedVolume` (shares), `totalTradedValue` (INR),
`deliveryQuantity` (shares), `deliveryPercent` (% of traded quantity), `applicableMargin`,
`securityVar`, `dailyVolatility`, `annualVolatility` (percent values as reported).

Observed source quirks handled by the parser:

- During live sessions `metaData.lastPrice` can be `null`, while `tradeInfo.lastPrice` holds
  the traded price. The parser takes the first non-zero value in priority order
  (`metaData.lastPrice`, `tradeInfo.lastPrice`, `metaData.closePrice`) and only uses an
  explicit zero if that is all the source provides. Both cases are unit-tested against live
  fixtures and synthetic payloads.
- Fields such as `finalCTSVWAP` may be reported as `0` intraday even while `averagePrice` is
  populated. The engine keeps `vwap=0.0` as reported and exposes `averagePrice` separately;
  it does not substitute one for the other.
- `priceBand` is kept as the raw `"lower-upper"` string, with `upperBand`/`lowerBand` parsed
  when numeric.
- `indexMembership` is a joined string of index names when the source provides one.

Quotes are unavailable for indices and for data not returned by the source (status reflects
the HTTP outcome). Quote TTL for caching is 30 seconds.

## 2. Intraday 1-day chart (`StockData::intraday`, `IntradaySeries`)

Requested only with `includeIntraday=true` (`fetchIntraday` also exists as an individual
method). This is the **current or last session's 1-day price chart**, not intraday history.

- Primary: `/api/NextApi/apiClient/marketWatchApi?functionName=getSymbolgraphData&identifier=<SYM>EQN&flag=1D`.
- Fallback if primary fails (non-2xx, unless cancelled):
  `/api/chart-databyindex-dynamic?index=<SYM>EQN&type=symbol`.
- On fallback success, metadata points to the fallback URL and notes say it was served by
  the fallback after a primary failure. If both fail, `sourceUrl` points at the fallback and
  notes record the primary error; the status follows the fallback's HTTP classification
  (e.g. primary 403 + fallback 404 => `Unavailable`).

Fields: `identifier`, `name`, `closePrice` (`std::optional<double>`), `dataAsOf`, and
`points` (`std::vector<IntradayPoint>`). Each point stores `epochMs` (source epoch
milliseconds), `timestampUtc` (derived ISO-8601 UTC for readability) and `price` (source
always supplies a number for each plotted point), plus `rawTime` if provided. Points are
kept in source order. Cache TTL is 60 seconds.

Limitations: no 5-day flag (probed `flag=5D` returned 404 with the parameters tried), no
historical intraday candles, and the chart is only as granular as the source's 1-day graph.

## 3. Historical EOD prices (`StockData::historical`, `HistoricalPrices`)

Primary API: `/api/historicalOR/generateSecurityWiseHistoricalData?from=DD-MM-YYYY&to=DD-MM-YYYY&symbol=...&type=priceVolumeDeliverable&series=ALL`.
Each row is one EOD candle. Stored fields (all optional except `date`, `series`, `source`):
`previousClose`, `open`, `high`, `low`, `lastPrice`, `close`, `vwap`, `tradedQuantity`
(shares), `tradedValue` (INR; `HistoricalPrices::valueCurrency = "INR"`), `trades`,
`deliveryQuantity`, `deliveryPercent`. `source` is `"nse.historicalOR"` for API rows,
`"nse.archive.udiff"` or `"nse.archive.legacy"` for archive-backfilled rows.

### Range and chunking

- Default range: `historyTo` defaults to today in IST; `historyFrom` defaults to `historyTo`
  minus `EngineOptions::defaultHistoryYears` (default 2 years). Explicit dates accept
  `YYYY-MM-DD`, `DD-MM-YYYY`, `DD-MMM-YYYY`, `DD/MM/YYYY` (see `Util.h` date helpers);
  invalid dates fail before any network call. `from` after `to` fails with
  `<from> is after <to>`.
- `historyFrom="earliest"` walks backward in `historyChunkDays` windows from `historyTo`
  until `historyEmptyChunksBeforeStop` consecutive windows are empty (floor `1990-01-01`).
  `truncated=true` if probing stopped before reaching the floor/history.
- The historical API is observed to return **at most 70 rows** per request. The engine asks
  for calendar windows of `historyChunkDays` (default 55; clamped 1..120) and recursively
  splits any window that returns 70 or more candles (when the window is longer than one day).
  With the default 2-year range this produced 14 windows and 500-508 candles per symbol in
  the live runs.
- Rows are deduplicated by `(date, series)` (API row wins over an archive row) and sorted
  ascending. `earliestDate`/`latestDate`, `apiRows`, `archiveRows`, `apiWindowsRequested`,
  `apiWindowsFailed` and `failedWindows` (strings `"from..to"`) are populated.
- `notes` summarises windows and rows, e.g. `window 55d: 14 API window(s), 0 failed; rows:
  503 API, 0 archive`.

### Archive backfill (suspected missing sessions)

If `EngineOptions::enableArchiveBackfill` and `StockDataRequest::archiveBackfill` are true,
weekday gaps of 3 or more consecutive days inside `[earliestDate, latestDate]` that have no
candle are treated as suspected missing sessions and re-fetched one date at a time from the
exchange EOD archives (independent of the live API):

- Trade date >= 2024-07-08: UDIFF zip
  `https://nsearchives.nseindia.in/content/cm/BhavCopy_NSE_CM_0_0_0_YYYYMMDD_F_0000.csv.zip`
  (single CSV inside; `TtlTrfVal` in INR).
- Trade date < 2024-07-08: legacy zip
  `https://nsearchives.nseindia.in/content/historical/EQUITIES/YYYY/MMM/cmDDMMMYYYYbhav.csv.zip`
  (month upper-case; `TOTTRDVAL` in INR).

Only archive files for those candidate dates are fetched, up to `maxArchiveBackfillDates`
(default 120) per history call. A 404/410 archive is treated as "no file for that date"
(holiday/not published) and is not counted as a fetch failure; transport errors, 5xx
exhaustion, rate limiting and 403s are recorded in `backfillFailures` and counted in `notes`
as failed. A found file yields a candle with the archive source. Remaining weekday gaps stay
listed in `suspectedMissingSessions` because exchange holidays, suspended trading and
missing archive files cannot be distinguished from absent sessions reliably. `notes` may
include `archive backfill: N candidate session(s), N candle(s) added, N failed` and mention
when the backfill budget was reached. No synthetic candle is ever interpolated.

### History status rules

- Cancelled call: `Failed` or `Partial` depending on data already obtained.
- No candles and no failed windows: `Empty` with a note such as
  `no candles returned for the requested range` (for a genuinely empty API range).
- No candles and some failed windows: the first failure's status (`RateLimited`, `Failed`,
  `AccessRestricted`, ...).
- Rows obtained cleanly: `Success`; any failed window, failed archive backfill or exceeded
  budget results in `Partial` (with failure details in `failedWindows`/`notes`/`error`).
- API window failures are isolated; successful windows and backfilled rows are preserved.

Limitations: API data before 01-Jan-1995 returned HTTP 500 in probes; archive availability
varies by era (legacy files were 404 for a 1996 probe and 200 for 2000+); EOD only, no
adjusted prices/splits, no corporate-action adjustment. Archive sources are exchange files,
not the website JSON API, and are labelled accordingly in each candle.

## 4. Financial results (`StockData::financials`, `FinancialData`)

Three metadata fields: `integratedMeta` (paged integrated filings listing),
`legacyMeta` (legacy Quarterly + Annual listings), `xbrlMeta` (XBRL download/parse stage).
`filings` contains every listing row from all sources, deduplicated across the two listing
types; `canonicalFilings()` returns pointers to the latest row per logical `(periodEnd,
basis)` sorted newest first.

### Listings

- Integrated filings: `/api/integrated-filing-results?index=equities&type=Integrated%20Filing-%20Financials&symbol=...&page=N&size=20`.
  Pagination starts at page 1 and stops when collected rows reach `totalCount`, a page is
  empty/short, or 50 pages (safety limit; partial if reached). Page failures after page 1
  make `integratedMeta` `Partial` but keep already-fetched rows. An empty `{"data":[]}` is a
  valid empty page (`Empty` when the whole listing is empty).
- Legacy: `/api/corporates-financial-results?index=equities&period=Quarterly&symbol=...` and
  the same with `period=Annual`. Both are fetched; failure of one yields `Partial` for
  `legacyMeta` while preserving rows from the other; `notes` gives per-period row counts.
- Each `FinancialStatement` stores `seqId`, `symbol`, `isin`, `companyName`, `basis`
  (`Consolidated`/`Standalone`/`Unknown`), `filingNature` (`Original`/`Revised`), `audited`,
  `resultType`, `relatingTo`, `sourceKind` (`integrated`/`legacy`), `periodStart`,
  `periodEnd` (ISO), `cumulative`, `broadcastAt`, `filedAt`, `revisedAt`, `revisedRemark`,
  `xbrlUrl`, `ixbrlUrl`, `pdfUrl`, `attachmentSize`.
- **Period-end is separate from broadcast/filing/revised timestamps.** `periodEnd` drives
  logical-quarter grouping; broadcast/filing/revised times are retained verbatim in their own
  fields.
- **Standalone and Consolidated are separate logical periods** (key includes `basis`).
- **Original and Revised filings for the same `(periodEnd, basis)` are one logical quarter.**
  The latest/revised row becomes canonical (`canonicalForPeriod=true`); superseded rows keep
  `canonicalForPeriod=false` and point to the canonical `seqId` in `supersededBy`. They are
  never counted as extra quarters (`canonicalPeriodCount` is the count of canonical groups).

### XBRL parsing

- The most recent `financialsMaxXbrl` filings with usable XBRL URLs are downloaded and
  parsed (default 24; `-1` means all available). Setting a limit stops after that many
  downloaded instances; `truncated=true`, `xbrlMeta.status=Partial`, and `xbrlMeta.notes`
  record e.g. `parsed 24 of 64 available XBRL instance(s) (limit 24 reached)`. Failures of
  individual XBRL downloads/parses are counted in `xbrlFailed`, leave those rows
  `xbrlParsed=false` with `parseNote`, and make the XBRL stage `Partial` while successful
  parses remain `Success` data.
- `FinancialStatement` always carries `xbrlAvailable` (listing has usable URL),
  `xbrlFetched`, `xbrlParsed`, and `facts` (`std::vector<XbrlFact>` with `conceptName`,
  `contextRef`, `unit`, `decimals`, `valueRaw`, optional numeric `value`, `periodStart`,
  `periodEnd`, `instant`, `dimensional`, `dimensions`, `primaryPeriod`). `value` is in the
  reporting unit: INR for `unitRef="INR"` (rupees, **not crore**) and INR/share for EPS.
- Headline fields extracted from dimension-free primary-period facts: `currency` (`INR`),
  `revenue`, `expenses`, `profitBeforeTax`, `netProfit`, `epsBasic`, `epsDiluted`,
  `financeCosts`, `depreciation`, `assets`, `cashAndCashEquivalents`, `xbrlPeriodStart`,
  `xbrlPeriodEnd`, `parseNote`. Each is `nullopt` when the tag is absent; the engine does not
  map another concept into a missing one.
- Tested mapping sets include the SEBI `in-capmkt` banking taxonomy concepts observed live
  (`Income` -> revenue, `ExpenditureExcludingProvisionsAndContingencies` -> expenses,
  `ProfitBeforeExtraordinaryItemsAndTax` -> profitBeforeTax, `ProfitLossForPeriod` ->
  netProfit, `Basic/DilutedEarningsPerShareBeforeExtraordinaryItems`, `Assets`,
  `CashAndBalancesWithReserveBankOfIndia` preferred for cash, etc.). XBRL parsing matches
  local names so namespace prefixes (`xbrli:`, `in-capmkt:`, `in-bse-shp:`) are irrelevant.
- Old/legacy instances where the headline context is cumulative year-to-date are marked
  `headlineIsCumulative=true` with a note containing `cumulative`; XBRL-period mismatch with
  the listing's `periodEnd` is kept (never overwritten) and adds a note containing `differs
  from listing periodEnd`.

Limitations: no PDF or iXBRL text extraction beyond the listed fields; XBRL taxonomies vary
by sector, so industry-specific concepts not in the mapping remain available in `facts` but
are not projected into headline fields; default limit 24 is a request-budget choice and is
explicitly flagged as `Partial`/`truncated`.

## 5. Announcements (`StockData::announcements`, `Announcements`)

Source: `/api/corporate-announcements?index=equities&symbol=...` with optional
`from_date`/`to_date` (formed from `announcementsFrom`/`announcementsTo` when provided;
`dateFiltered=true`). The endpoint returns the full history in one response (no pagination)
for the symbols probed (up to ~3,400 rows). Parser deduplicates by `seq_id`, preserves all
other rows, and records `notes` like `1 duplicate seq_id rows removed`.

Fields per `Announcement`: `seqId`, `symbol`, `companyName`, `isin`, `category`, `headline`,
`description`, `attachmentUrl`, `attachmentSize`, `broadcastAt`, `disseminatedAt`,
`timestampRaw`, `industry`, `xbrlUrl`, optional `hasXbrl`. Raw timestamps are preserved.
Cache TTL is 600 seconds.

## 6. Shareholding pattern (`StockData::shareholding`, `ShareholdingData`)

`meta` covers the listing; `xbrlMeta` covers the SHP XBRL downloads/parses.

- Listing: `/api/corporate-share-holdings-master?index=equities&symbol=...` returns quarterly
  rows (46 for HDFCBANK, 48 for RELIANCE during probing). All rows are retained, sorted by
  `periodEnd` descending. `ShareholdingReport` stores `periodEnd` (ISO from `date`),
  `broadcastDate`, `submissionDate`, `xbrlUrl`, `recordId`, `companyName`, `isin`, `revised`,
  `revisedDate`, `revisedRemark`, and raw listing strings `listingPromoterRaw`,
  `listingPublicRaw`, `listingEmployeeRaw` (these listing summary strings are unreliable at
  the source, e.g. HDFCBANK sends public `100` and promoter `0`; they are kept raw and not
  trusted for category values).
- Revised rows for the same `periodEnd` are grouped: the latest wins by revised flag /
  numeric `recordId` / submission date; canonical rows have `latestForPeriod=true`, others
  are `false` with `supersededByRecordId` set. XBRL is parsed only for canonical rows up to
  `shareholdingMaxXbrl` unique instances (default 8; `-1` = all). Candidate URLs are
  deduplicated before the limit is applied (46 listing rows -> 37 unique XBRL URLs for
  HDFCBANK). `truncated=true` and `xbrlMeta.status=Partial` when the limit is reached, with a
  note like `parsed 8 of 37 available SHP XBRL instance(s) (limit 8 reached)`.
- Each parsed report has `xbrlParsed=true`, optional `totalShares` (from the
  `ShareholdingPattern` member context), `categories` (one `ShareholdingCategory` per
  `CategoryOfShareholdersAxis` member, e.g. `MutualFundsOrUTI`, with optional `shares` and
  `percentage`) and `summaryCategories` (subset for `ShareholdingPattern`,
  `ShareholdingOfPromoterAndPromoterGroup`, `PromoterAndPromoterGroup`, `PublicShareholding`,
  `NonPromoterNonPublic`, `EmployeeBenefitsTrusts` when present).
- **Percentage unit:** `percentage` is the raw `ShareholdingAsAPercentageOfTotalNumberOfShares`
  value with `unitRef="pure"` as reported, i.e. a fraction (0.0126 means 1.26%). It is not
  multiplied by 100. Some source summary facts themselves are rounded (e.g. `1` or `0` in the
  fixture); the engine stores what the source says, not a recomputed value.
- Failures: individual XBRL failures are counted in `xbrlFailed`, leave `parseNote`, and make
  the XBRL stage `Partial`/failed while listing rows remain. `xbrlMeta` status is `Success`
  only when at least one instance downloaded and none failed/were truncated/cancelled.

Limitations: only the category-level facts above are projected; detailed shareholder-level
names/PAN (masked at source) are not extracted into a separate model. BSE fallback (below)
populates listing-level report rows only, without SHP category XBRL.

## 7. Derivatives / F&O (`StockData::derivatives`, `DerivativesData`)

Fetched when `includeDerivatives=true` for equities, and always for index symbols.
`DerivativesData` has three metadata fields: `meta` (active contract quotes),
`contractsMeta` (expiry/strike contract info), `chainMeta` (option chain v3). The embedded
`optionChain.meta` mirrors `chainMeta`.

The three pieces are also available as independent functions so callers do not have to fetch
option-chain data when they only want futures/options quotes or expiries/strikes:

- `engine.fetchDerivativeQuotes(symbol, cancel)` -> `DerivativeQuotes` (only active F&O
  contract quotes; no contract-info or option-chain request).
- `engine.fetchDerivativeContracts(symbol, cancel)` -> `DerivativeContracts` (only expiry dates
  and strike prices; no quotes or option-chain request).
- `engine.fetchOptionChain(symbol, expiry, cancel)` -> `OptionChain` (option chain only; an
  empty expiry resolves the nearest expiry via contract info first). `engine.fetchDerivatives`
  remains the convenience bundle that fetches all three.

`fetchStock()` has `includeDerivatives=false` by default for equities, so option-chain data
is not requested unless the caller opts in or calls `fetchOptionChain()`/`fetchDerivatives()`
explicitly. Index symbols always fetch the derivatives bundle (no equity datasets apply).

1. **Active contracts:** `/api/NextApi/apiClient/GetQuoteApi?functionName=getSymbolDerivativesData&symbol=...`.
   `quotes` holds `FnoContractQuote` rows: `identifier`, `instrumentType` (`FUTIDX`, `OPTIDX`,
   `FUTSTK`, `OPTSTK`, ...), `expiryDate` (raw `DD-MMM-YYYY`), `optionType`, optional
   `strikePrice`, `lastPrice`, `change`, `openPrice`, `highPrice`, `lowPrice`, `closePrice`,
   `openInterest`, `changeInOpenInterest`, `underlying`. `quotesTimestamp` is the source
   timestamp. An empty contract list is marked `Success` with note `no active F&O contracts
   returned for this underlying` (not fabricated).
2. **Expiries/strikes:** `/api/option-chain-contract-info?symbol=...` populates `expiryDates`
   and sorted `strikePrices`; `contractsMeta.recordCount` is the number of expiries.
3. **Option chain v3:** `/api/option-chain-v3?type=Indices|Equity&symbol=...&expiry=DD-MMM-YYYY`.
   If `derivativeExpiry` is empty, the nearest expiry (`expiryDates.front()`) is requested;
   otherwise the caller's value is normalised to `DD-MMM-YYYY`. If no expiry is known and none
   was requested, `chainMeta` is `Unavailable` with `no expiry date available`; if cancelled
   before the call, `chainMeta` is `Failed` with `cancelled`.
   The parsed `OptionChain` contains `symbol`, `instrumentKind`, `expiryDate`, `timestamp`,
   optional `underlyingValue`, `expiryDates`, `strikePrices`, `rows` (sorted by strike,
   each with `strikePrice`, `hasCe`/`hasPe` and `OptionLeg ce/pe`), and totals
   (`totalCeOpenInterest`, `totalPeOpenInterest`, `totalCeVolume`, `totalPeVolume`). Rows
   without `strikePrice` are skipped and noted (Partial if some skipped; failure if all
   skipped); CE/PE legs may be absent. Fields such as `impliedVolatility` are optional and
   may be source `0`. `chainMeta.dataAsOf` is the chain timestamp.

Live reference snapshot (2026-12-23, NIFTY): 1,009 active contracts, 18 expiries, 315
strikes, nearest expiry 29-Dec-2026, 191 chain rows, underlying 25,430.35. Cache TTLS:
contract quotes 30 s, contract info 1 h, option chain 30 s.

Limitations: no historical F&O data (`foCPV`), no historical index/VIX series, no Greeks or
OI time series, no F&O bhavcopy ingestion; the option chain is a single-expiry snapshot.

## 8. Corporate disclosures

All are equity-only datasets with their own `DatasetMeta`.

- **Corporate actions** (`CorporateActions`, `/api/corporates-corporateActions?index=equities&symbol=...`):
  the source returns only the 20 most recent rows (date filters did not expand the window in
  probes). Fields: `symbol`, `companyName`, `series`, `isin`, `subject`, `exDate` (ISO when
  parseable, else raw; empty for `-`), `recordDate`, `bookClosureStart`, `bookClosureEnd`,
  `ndStartDate`, `ndEndDate`, `faceValue` (raw string), `broadcastAt`.
- **Board meetings** (`BoardMeetings`, `/api/corporate-board-meetings?...`): 20 most recent
  rows; `symbol`, `companyName`, `isin`, `meetingDate`, `purpose`, `description`,
  `broadcastAt`, `attachmentUrl`, `meetingType`, `originalMeetingDate` (source typo
  `oriiginalMeetingDate` mapped), `proposedMeetingDate`.
- **Event calendar** (`EventCalendar`, `/api/event-calendar?...`): up to ~66-72 historical
  rows back to ~2005; `symbol`, `company`, `purpose`, `description`, `date`.
- **Annual reports** (`AnnualReports`, `/api/annual-reports?...`): `companyName`, `fromYear`,
  `toYear`, `submissionType`, `broadcastAt`, `disseminatedAt`, `fileName` (PDF URL),
  `attachmentSize`. Only links and metadata are stored; PDFs are not downloaded or parsed.

Cache TTL for corporate actions/board meetings/event calendar/annual reports is 3600 s.

## 9. Governance

Each governance dataset is exposed individually via `fetchCreditRatings()`,
`fetchInsiderTrading()` and `fetchPledgedData()`; `fetchGovernance()` is only a convenience
bundle returning all three.

- **Credit ratings** (`CreditRatings`, `/api/corporate-credit-rating?index=equities&symbol=...`):
  the route is **not symbol-filtered** server-side and returned ~707-852 rows across many
  companies in probes. The engine first requests company identity via
  `GetQuoteApi?functionName=getMetaData&symbol=...` (`isin`, `companyName`), then filters
  the rows client-side by ISIN / company name / symbol. `clientSideFiltered=true` and notes
  record e.g. `source returned 707 credit-rating rows across companies (route is not
  symbol-filtered); 0 matched ISIN/company name/symbol`. If identity cannot be obtained, the
  engine keeps the unfiltered rows, marks the dataset `Partial`, adds a note, and copies the
  identity lookup error into `meta.error` (e.g. `HTTP 404 not available at source`). If
  identity is obtained and no row matches, the result is `Empty` (this occurred for HDFCBANK,
  RELIANCE, TCS and INFY in the live run because the snapshot contained no rows for them).
  Fields per `CreditRating`: `appId`, `symbol`, `companyName`, `isin`, `subject`, `agency`,
  `rating`, `ratingAction`, `outlook`, `ratingDateRaw` (`DD-MM-YYYY`), `reportingDate`,
  `broadcastAt`, `earlierAvailable`, `earlierAgency`, `earlierRating`,
  `earlierRatingAction`, `earlierOutlook`, `symbolMatched`. Cache TTL 1800 s (identity
  lookup metadata is cached 86400 s).
- **Insider trading / PIT** (`InsiderTrading`, `/api/corporates-pit?...`): source returns the
  latest 20 disclosures for the symbol in probes. Fields include `did`, `pid`, `symbol`,
  `company`, `acquirerName`, `personCategory`, `acquisitionMode`, `transactionType`,
  `securityType`, optional `buyQuantity`, `buyValue`, `sellQuantity`, `sellValue`,
  `securitiesAcquired`, `beforeShares`, `beforePercent`, `afterShares`, `afterPercent`,
  `fromDate`, `toDate`, `intimationDate`, `date`, `xbrlUrl`. Cache TTL 1800 s.
- **Pledged shares** (`PledgedData`, `/api/corporate-pledgedata?...`): `PledgeRecord` stores
  `companyName`, `periodEnd` (raw `shp`), `broadcastAt`, optional `promoterHoldingPercent`,
  `promoterSharesPledgedPercent`, `sharesPledged`, `promoterHoldingShares`,
  `publicHoldingShares`, `totalIssuedShares`, `totalDematShares`, `nbfcPromoterShares`,
  `nbfcNonPromoterShares`. Probes returned 1 summary row per symbol. Cache TTL 1800 s.

Both PIT and pledge data are only 20/1 recent rows as returned by the source; no full history.

## 10. BSE fallback (opt-in, disabled by default)

BSE's API responded inconsistently (mostly 403, occasional 200) during research. Because of
that, `EngineOptions::enableBseFallback` defaults to **false** and `BSEProvider` is not used
unless explicitly enabled. Only verified routes are implemented:
`BseIndiaAPI/api/Corp_Shareholding_ng/w`, `AnnSubCategoryGetData/w`, and `TabResults_PAR/w`.
No verified BSE quote route exists.

When `enableBseFallback=true`, `bseScripCode` is non-empty and the symbol is not an index:

- **Shareholding listing fallback:** if the NSE listing result is not usable (status is not
  `Success` or `Partial`, i.e. `Empty`, `Unavailable`, `Failed`, `RateLimited` or
  `AccessRestricted`), the engine calls `BSEProvider::fetchShareholding(scripCode)`. Rows from
  BSE's `Table` are mapped to `ShareholdingReport` (periodEnd, companyName, broadcastDate,
  recordId `BSE:<scrip>:<periodEnd>`, no XBRL URL). If BSE returns rows, the NSE listing meta
  becomes `Partial` (with a BSE fallback note) and `xbrlMeta` becomes `Unavailable` because no
  SHP XBRL is parsed for BSE rows. If BSE also fails, the original NSE status is kept and a
  note `BSE fallback attempted for scrip <scrip>: <status>` is appended. BSE 401/403 is
  reported as `AccessRestricted`, never bypassed.
- **Quote:** there is no verified BSE quote endpoint, so even when allowed the engine never
  fills prices from BSE. If an equity quote is unusable and fallback is allowed with a scrip
  code, it only appends a note (`no verified BSE quote endpoint exists; NSE quote result kept
  unchanged`).

BSE `get` calls disable HTTP caching (`useCache=false`). BSE shareholding fallback is tested
offline with a fake transport and real-shaped rows; it is not part of the live runs.

## 11. Explicitly missing / not implemented

- AGM/EGM, voting results, SAST, related-party transactions, investor complaints: probed
  routes returned 404; not implemented.
- Historical derivatives and historical index/VIX data: small payloads/probes only, not
  integrated into the typed model.
- Intraday history beyond the current/last-session 1-day chart.
- PDF text extraction for annual reports, filings or attachments; only links/sizes/metadata.
- Market context datasets (market status, all indices, FII/DII activity, bulk/block/short
  deals, turnover, large deals, daily reports, holiday master, master quote): probed but out
  of scope.
- Full SHP shareholder-level detail or credit-rating global history beyond what the route
  returns.
- Adjusted corporate-action prices, splits/bonus adjustments, total-return series.
- BSE datasets other than the opt-in shareholding listing fallback; no BSE quote exists.

## 12. Compliance

- NSE Terms of Use (static page checked 15 Dec 2026) prohibit systematic automated
  collection, scraping, caching, redistribution or commercial exploitation without written
  permission; `robots.txt` allowing crawling does not override those terms.
- The engine defaults to polite pacing options and exposes `minRequestIntervalMs`,
  `maxConcurrentRequests`, `historyWindowPauseMs` and default cache TTLs; it never bypasses
  401/403 bot-manager or login restrictions. For production/commercial use, use an
  authorised/licensed NSE data feed.
