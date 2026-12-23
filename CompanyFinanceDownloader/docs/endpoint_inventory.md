# NSE / BSE endpoint inventory (probed 22 Dec 2026)

All facts below were observed by live probes from this workspace (`curl` 8.x, browser-like
`User-Agent`, `Accept: application/json, text/plain, */*`, `Referer: https://www.nseindia.in/`,
`--compressed`). Raw responses from every probe are preserved under `research/samples/`.
None of these endpoints is a documented, versioned, contractual API. They are the JSON
routes used by the NSE website itself and may change without notice.

## 1. Hosts and access behaviour

| Host | Purpose | Observed |
|---|---|---|
| `https://www.nseindia.in` | primary website + JSON APIs | `200` for all routes listed below; invalid equity symbol → `404` JSON |
| `https://www.nseindia.com` | old website host | `403` (Akamai bot manager) from this environment |
| `https://nsearchives.nseindia.in` | XBRL/XML/PDF/CSV/ZIP and RSS attachments | `200` for valid file URLs; `404` for non-existent dates |
| `https://www.bseindia.com` / `https://api.bseindia.com` | BSE website / BSE API | inconsistent: some requests `200`, others `403` depending on exact header set |

NSE `robots.txt` returns `Allow: /` for `*`, **but** the NSE Terms of Use (static page
`/static/nse-terms-of-use`, updated 15 Dec 2026) prohibit systematic automated collection,
scraping, caching, redistribution or commercial exploitation of NSE website content without
written permission. API access is not licensed by these endpoints. See
`docs/datasets_and_limitations.md` §Compliance.

## 2. Equity quote, metadata and intraday

| Dataset | Method + URL | Params | Observed result |
|---|---|---|---|
| Live equity quote | `GET /api/NextApi/apiClient/GetQuoteApi` | `functionName=getSymbolData&marketType=N&series=EQ&symbol=HDFCBANK` | `200`; `equityResponse[0]` = `{orderBook, metaData, tradeInfo, priceInfo, secInfo, lastUpdateTime}`. Invalid symbol → `404 {"error":"Unexpected end of JSON input"}`. Legacy `/api/quote-equity` returned `403`. |
| Symbol metadata | `GET /api/NextApi/apiClient/GetQuoteApi` | `functionName=getMetaData&symbol=HDFCBANK` | `200` |
| Registration details | `GET /api/NextApi/apiClient/GetQuoteApi` | `functionName=getRegDetails&symbol=HDFCBANK` | `200` |
| Intraday 1-minute chart | `GET /api/NextApi/apiClient/marketWatchApi` | `functionName=getSymbolgraphData&identifier=HDFCBANKEQN&flag=1D` | `200`; `{identifier,name,grapthData:[[epochMs, price],...], closePrice}` |
| Intraday chart (alternate) | `GET /api/chart-databyindex-dynamic` | `index=HDFCBANKEQN&type=symbol` | `200`; `{grapthData, closePrice, identifier, name}` |
| Intraday 5-day | same `marketWatchApi` with `flag=5D` | — | `404` with `identifier=`; needs different params → not used |
| Historical trade data | `GET /api/NextApi/apiClient/GetQuoteApi` | `functionName=getHistoricalTradeData&symbol=HDFCBANK&series=EQ&fromDate=01-12-2026&toDate=10-12-2026` | `200`; 8 rows; daily OHLC + 52-week high/low |
| Market status | `GET /api/marketStatus` | — | `200` |
| All indices | `GET /api/allIndices` | — | `200` |
| Index constituents | `GET /api/equity-stock-indices` | `index=NIFTY 50` | `200`; 51 entries |
| Bulk / block / short deals | `GET /api/historicalOR/bulk-block-short-deals` | `optionType=bulk_deals\|block_deals\|short_selling&from=DD-MM-YYYY&to=DD-MM-YYYY&csv=true` | `200 text/csv` |
| Large deals snapshot | `GET /api/snapshot-capital-market-largedeal` | — | `200` |
| Market turnover | `GET /api/market-turnover` | — | `200` |
| FII/DII activity | `GET /api/fiidiiTradeReact` | — | `200` (2 rows) |
| Holiday master | `GET /api/holiday-master` | `type=trading` | `200`; keyed by segment (`CM`, `FO`, …), 2026 only |
| Daily reports | `GET /api/daily-reports` | `key=CM` | `200` |
| Master quote list | `GET /api/master-quote` | — | `200` |
| Results comparison | `GET /api/results-comparision` (source spelling) | `symbol=RELIANCE` | `200` |
| Quote-derived datasets | `/api/equity-meta-info`, `/api/NextApi/apiClient/marketWatchApi?functionName=getBlockDealsData` | — | not required for the implemented engine |

Quote sample notes: `orderBook` and some price fields were `0` while the market was closed
(`HDFCBANK` 22-Dec-2026 16:00 IST). Zero is ambiguous at this source, so the engine stores
`std::optional` and keeps the raw value; it never treats `0` as "missing" or vice versa.

## 3. Historical EOD prices (equity)

### 3.1 Website API (primary)

`GET https://www.nseindia.in/api/historicalOR/generateSecurityWiseHistoricalData`
with `symbol`, `from=DD-MM-YYYY`, `to=DD-MM-YYYY`, `type=priceVolumeDeliverable`, `series=ALL`.

- `200`, body `{"data":[...]}`; row fields: `CH_SYMBOL, CH_SERIES, mTIMESTAMP, CH_PREVIOUS_CLS_PRICE,
  CH_OPENING_PRICE, CH_TRADE_HIGH_PRICE, CH_TRADE_LOW_PRICE, CH_LAST_TRADED_PRICE,
  CH_CLOSING_PRICE, VWAP, CH_TOT_TRADED_QTY, CH_TOT_TRADED_VAL, CH_TOTAL_TRADES, CH_TIMESTAMP,
  COP_DELIV_QTY, COP_DELIV_PERC`.
- **Hard cap: 70 rows per response.** A 22-Aug-2026→22-Dec-2026 request (~84 trading days)
  and a 5-year request both returned the same 70 most recent rows (10-Sep-2026→22-Dec-2026).
  Requests of ≤ 1 quarter (e.g. 01-Jan→31-Mar of 2026/2025/2024/2020/2010) returned the
  complete 60–65 rows for that window, oldest first. Conclusion: the API is complete only for
  windows whose trading-day count ≤ 70; the engine chunks by calendar days (default 55) and
  auto-splits any window that returns 70 rows.
- Start date 01-01-1995 → `500 Error`. Data on/after 04-Jan-2010 and 01-Jan-2020 worked.
- `type=priceVolumeDeliverable` includes delivery quantity/percentage.
- `CH_TOT_TRADED_VAL` is in **INR** (not lakhs). Archives use different units (below).

### 3.2 Exchange EOD bhavcopy archives (verified fallback)

| Era | URL template | Verified | Units |
|---|---|---|---|
| UDIFF, trade date ≥ 2024-07-08 | `https://nsearchives.nseindia.com/content/cm/BhavCopy_NSE_CM_0_0_0_YYYYMMDD_F_0000.csv.zip` | 2024-07-05, 2024-07-08, 2026-12-21, 2026-12-22 → `200 application/zip`, ~165–210 KB | INR (`TtlTrfVal`), single CSV inside ZIP |
| Legacy, trade date < 2024-07-08 | `https://nsearchives.nseindia.com/content/historical/EQUITIES/YYYY/MMM/cmDDMMMYYYYbhav.csv.zip` (uppercase month) | 2023-01-02, 2024-07-05, 2010-01-04, 2000-01-03 → `200`; 2024-07-08 → `404`; 1996 probe → `404` | `TOTTRDVAL` in INR; `TURNOVER` absent |
| Delivery full bhavcopy | `https://nsearchives.nseindia.com/products/content/sec_bhavdata_full_DDMMYYYY.csv` | 2024-07-05, 2026-12-21 → `200 text/csv`; 2000 → `404` | INR; includes `DELIV_QTY`, `DELIV_PER` with `-` for missing |
| Index close | `https://nsearchives.nseindia.com/content/indices/ind_close_all_DDMMYYYY.csv` | 2026-12-21 → `200` | not used for equity history |
| F&O bhavcopy | `https://nsearchives.nseindia.com/content/fo/BhavCopy_NSE_FO_0_0_0_YYYYMMDD_F_0000.csv.zip` | 2026-12-21 → `200` (1.39 MB) | not used |
| Lot sizes | `https://nsearchives.nseindia.com/content/fo/fo_mktlots.csv` | `200` | not used |

UDIFF columns: `TradDt, BizDt, Sgmt, FinInstrmTp, FinInstrmId, ISIN, TckrSymb, SctySrs, XpryDt,
FininstrmActlXpryDt, StrkPric, OptnTp, FinInstrmNm, OpnPric, HghPric, LwPric, ClsPric, LastPric,
PrvsClsgPric, UndrlygPric, SttlmPric, OpnIntrst, ChngInOpnIntrst, TtlTradgVol, TtlTrfVal,
TtlNbOfTxsExctd, SsnId, NewBrdLotQty, Rmks, Rsvd1..4`.

Legacy columns: `SYMBOL, SERIES, OPEN, HIGH, LOW, CLOSE, LAST, PREVCLOSE, TOTTRDQTY, TOTTRDVAL,
TIMESTAMP, TOTALTRADES, ISIN,`.

## 4. Corporate announcements, actions and governance

| Dataset | Endpoint | Observed |
|---|---|---|
| Announcements | `GET /api/corporate-announcements?index=equities&symbol=RELIANCE[&from_date=DD-MM-YYYY&to_date=DD-MM-YYYY]` | `200`; 3,387 rows for RELIANCE (back to ~2004), newest first, not paginated. Dedupe on `seq_id`. Fields include `an_dt, exchdisstime, desc, attchmntText, attchmntFile, attFileSize, hasXbrl, seq_id, symbol, sm_name, sm_isin, smIndustry, sort_date, dt`. |
| Corporate actions | `GET /api/corporates-corporateActions?index=equities&symbol=RELIANCE` | `200`; 20 most recent rows (also returns 20 with explicit 2000–2026 date range → fixed recent window). Fields `exDate, recDate, bcStartDate, bcEndDate, ndStartDate, ndEndDate, subject, faceVal, series, isin, comp, caBroadcastDate`; date format `DD-MMM-YYYY` or `-`. |
| Board meetings | `GET /api/corporate-board-meetings?index=equities&symbol=RELIANCE` | `200`; 20 most recent rows; `bm_date, bm_purpose, bm_desc, bm_timestamp, attachment, ixbrl, meetingType, oriiginalMeetingDate, proposedMeetingDate, sysTime`. |
| Event calendar (history) | `GET /api/event-calendar?index=equities&symbol=RELIANCE` | `200`; 66 rows back to 2005; `symbol, company, purpose, bm_desc, date`. |
| Annual reports | `GET /api/annual-reports?index=equities&symbol=RELIANCE` | `200`; `{data:[17]}`; `fromYr, toYr, submission_type, broadcast_dttm, disseminationDateTime, fileName (PDF URL), attFileSize`. |
| Credit ratings | `GET /api/corporate-credit-rating?index=equities&symbol=RELIANCE` (unfiltered) | `200`; **852 rows across all companies**, not filtered by `symbol` in the probe; `DateofCR` as `DD-MM-YYYY`, `BroadcastDateTime` as `DD-MMM-YYYY HH:MM:SS`. Global date range query (`from_date=01-01-2026&to_date=22-12-2026`, 251 KB) also works. The engine filters rows client-side by ISIN/symbol/company and documents this. |
| Insider trading (PIT) | `GET /api/corporates-pit?index=equities&symbol=RELIANCE` | `200`; `{acqNameList, data:[...]}`; fields `acqName, personCategory, acqMode, tdpTransactionType, buyQuantity, sellquantity, buyValue, sellValue, secAcq, befAcqSharesNo, afterAcqSharesNo, acqfromDt, acqtoDt, intimDt, date, did, pid, xbrl`. |
| Pledged shares | `GET /api/corporate-pledgedata?index=equities&symbol=RELIANCE` | `200`; summary records with strings, `shp` date `DD-MMM-YYYY`. |
| AGM/EGM, voting, SAST, related-party | `/api/corporates-agm-egm`, `/api/agm-egm`, `/api/corporate-voting`, `/api/corporates-voting`, `/api/corporates-sast`, `/api/corporate-related-party-transactions`, `/api/corporate-governance`, `/api/corporate-investor-complaints` | `404` on all probed spellings → **not implemented** (see limitations). |
| RRS/CSV circulars | `/api/circulars`, `/api/ipo-current-issue`, `/api/etf` | not probed → out of scope |

## 5. Financial results (XBRL-based)

### 5.1 Integrated filings (Ind-AS, FY25 onwards)

`GET /api/integrated-filing-results?index=equities&type=Integrated%20Filing-%20Financials&symbol=RELIANCE&page=1&size=20`

- `200`; `{data:[...], size, page, totalCount}`. `page` in the body is 0-based even when
  requesting `page=1`. Each row: `seq_Id, qe_Date (DD-MMM-YYYY), broadcast_Date, creation_Date,
  consolidated (Consolidated/Standalone), audited (Audited/Un-Audited), type_Sub (Original/Revised),
  revised_Date, revision_Remark, xbrl, ixbrl, pdf_attach, attFileSize, attFileSize, cmName, diff`.
- RELIANCE: `totalCount=14` (7 quarters × standalone/consolidated, back to Q3 FY25), no credits to older filings.
- `xbrl` URL e.g. `https://nsearchives.nseindia.in/corporate/xbrl/INTEGRATED_FILING_INDAS_1750537_30102026093254_WEB.xml` → `200 application/xml` (~9.4 KB compressed, 103 KB saved as fixture).

### 5.2 Legacy financial results (pre-integrated)

`GET /api/corporates-financial-results?index=equities&period=Quarterly|Annual&symbol=RELIANCE`

- Without `period`, only 6 rows are returned. With `period=Quarterly`: 130 rows back to 2005;
  with `period=Annual`: separate annual-result rows. Rows include `audited, broadCastDate,
  filingDate, fromDate, toDate, consolidated (Consolidated/Non-Consolidated), cumulative,
  financialYear, indAs, relatingTo, period, xbrl, resultDetailedDataLink, seqNumber, isin, symbol`.
- Rows without XBRL have `xbrl` ending in `/-`. Legacy Ind-AS URLs e.g.
  `https://nsearchives.nseindia.in/corporate/xbrl/INDAS_117297_1348248_16012025081520.xml`
  → `200`; older `INDAS_104634_1106038_22042024074704.xml` → `200`.
- Some legacy rows have no broadcast date (`None`). Period end (`toDate`) is kept separate from
  broadcast/filing/revised timestamps.

### 5.3 XBRL instance content (verified)

- Root element and children are commonly namespace-prefixed in live files (`xbrli:xbrl`,
  `xbrli:context`, `xbrli:period`, facts such as `in-capmkt:*` or `in-bse-shp:*`). The parser
  matches XML local names, so prefixes do not affect fact extraction.
- Facts are direct children of the root with `contextRef`, optional `unitRef` and `decimals`.
- Contexts (`xbrli:context`) give `startDate`/`endDate` or `instant`; durations `OneD` and
  `FourD` are quarter and year-to-date in Q1–Q3 samples; Q4/annual has `OneD` = `FourD`.
- Observed general taxonomy tags: `RevenueFromOperations, Expenses, ProfitBeforeTax,
  ProfitLossForPeriod, BasicEarningsLossPerShareFromContinuingOperations, FinanceCosts,
  DepreciationDepletionAndAmortisationExpense, Assets, EquityAndLiabilities,
  CashAndCashEquivalents`.
- Observed `in-capmkt` banking-taxonomy tags mapped by the parser: `Income` (preferred over
  `TotalIncome` after `RevenueFromOperations*` for revenue),
  `ExpenditureExcludingProvisionsAndContingencies`/`OperatingExpenses` (expenses),
  `ProfitBeforeExtraordinaryItemsAndTax`,
  `ProfitLossFromOrdinaryActivitiesAfterTax`/`ProfitLossAfterTax` (net profit),
  `BasicEarningsPerShareBefore/AfterExtraordinaryItems`,
  `DilutedEarningsPerShareBefore/AfterExtraordinaryItems`, `Assets`,
  `CashAndBalancesWithReserveBankOfIndia`/`CashAndCashEquivalentsCashFlowStatement` (cash,
  with balance-sheet cash preferred). Concepts outside the mapping stay in `facts` and
  headline fields remain `nullopt`.
- Units: `INR` with `decimals=-7` (values in rupees), EPS `INRPerShare`.
- Contexts with dimensions (`CategoryOfShareholdersAxis`, segment members) are flagged
  `dimensional=true` and excluded from headline extraction.

## 6. Shareholding patterns

- Listing: `GET /api/corporate-share-holdings-master?index=equities&symbol=HDFCBANK` → `200`;
  46 quarterly rows (2015→2026) for HDFCBANK, 48 for RELIANCE. Fields: `date, broadcastDate,
  submissionDate, pr_and_prgrp, public_val, employeeTrusts, xbrl, revisedData, revisedStatus,
  revisedDate, revisedRemark, xbrlFileSize, isin, name, symbol, recordId, desc`. `pr_and_prgrp`,
  `public_val`, `employeeTrusts` are unreliable strings (HDFCBANK shows promoter `0`, public `100`);
  the engine preserves them raw and extracts categories from XBRL.
- XBRL: `https://nsearchives.nseindia.in/corporate/xbrl/SHP_1733480_06102026050037_WEB.xml`
  → `200`; ~231 KB fixture for HDFCBANK. Facts like `ShareholdingAsAPercentageOfTotalNumberOfShares`
  and `NumberOfShares` are per context; the category comes from the `CategoryOfShareholdersAxis`
  explicit member (e.g. `in-bse-shp:MutualFundsOrUTIMember`). Taxonomy: `in-bse-shp` schema
  2025-10-31. `SHP_` files are ~0.5 MB for large caps; the engine parses the latest N (default 8).

## 7. Derivatives (F&O)

| Dataset | Endpoint | Observed |
|---|---|---|
| Expiries + strikes | `GET /api/option-chain-contract-info?symbol=NIFTY` (and `HDFCBANK`) | `200`; `{expiryDates:[18], strikePrice:[315]}` for NIFTY |
| Option chain v3 | `GET /api/option-chain-v3?type=Indices&symbol=NIFTY&expiry=22-Dec-2026` | `200` (~253 KB, 118 rows); `type=Equity&symbol=HDFCBANK&expiry=29-Dec-2026` → `200` (39 rows, 3 expiries) |
| Option chain expiry dropdown | `GET /api/NextApi/apiClient/GetQuoteApi?functionName=getOptionChainDropdown&symbol=NIFTY` | `200` |
| All active F&O contracts for underlying | `GET /api/NextApi/apiClient/GetQuoteApi?functionName=getSymbolDerivativesData&symbol=NIFTY` (or `HDFCBANK`) | `200`; NIFTY 1,330 contracts (697 KB), HDFCBANK 131 contracts (68 KB); fields `identifier, instrumentType, expiryDate, optionType, strikePrice?, lastPrice, change, openPrice, highPrice, lowPrice, closePrice, openInterest, changeinOpenInterest, underlying?` |
| Legacy option chain | `/api/option-chain-equities`, `/api/option-chain-indices` | returned `{}` → not used |
| Historical F&O | `/api/historicalOR/foCPV?instrumentType=FUTSTK&symbol=HDFCBANK&from=...&to=...&csv=true` | `200` (JSON reported content-type, 8 rows); `optionType=CE&strikePrice&expiryDate&year` also `200`; `/api/historical/fo/derivatives/meta` returned **503** |
| Historical index/Vix | `/api/historicalOR/vixhistory?from&to&csv=true` (706 B), `/api/historicalOR/indicesHistory?indexType=NIFTY 50&...` (773 B) | `200`; small payloads, not fully characterised → not implemented |

Option chain row fields (CE/PE): `PChange, buyPrice1, buyQuantity1, change, changeinOpenInterest,
expiryDate, identifier, impliedVolatility, lastPrice, openInterest, optionType (null),
pchangeinOpenInterest, sellPrice1, sellQuantity1, strikePrice, totalBuyQuantity,
totalSellQuantity, totalTradedVolume, underlying, underlyingValue`. `impliedVolatility` is `0`
when not available. Some CE/PE objects can be absent.

## 8. RSS feeds (verified `200 application/xml`)

`https://nsearchives.nseindia.com/content/RSS/<name>.xml` for `Annual_Reports, Board_Meetings,
Corporate_action, Financial_Results, InsiderTrading, Shareholding_Pattern, Voting_Results,
Related_Party_Trans, Sast_Regulation29, Sast_Regulation31, Corporate_Governance,
Investor_Complaints, Circulars, Daily_Buyback, BRSR, Offer_Documents, ...` (list scraped from
`/static/rss-feed`). RSS is latest-items only (no archive); not implemented as a dataset.

## 9. BSE (secondary / fallback research)

`api.bseindia.com` responses vary with exact header sets (browser UA, `Accept-Encoding`,
`Referer`, sometimes `Origin`). Probes on 22 Dec 2026:

| Endpoint | Observed |
|---|---|
| `GET /BseIndiaAPI/api/Corp_Shareholding_ng/w?scripcode=500325&flag=0&indtype=` | `200` twice (34 KB JSON), `403` on later attempts with the same shape |
| `GET /BseIndiaAPI/api/AnnSubCategoryGetData/w?pageno=1&strCat=Result&strPrevDate=20261001&strToDate=20261031&strSearch=P&strScrip=500325&strType=C&subcategory=-1` | once `200` (656 B), later `403` |
| `GET /BseIndiaAPI/api/TabResults_PAR/w?scripcode=500325&tabtype=RESULTS` | `200` once (1.5 KB: `col1..col4`, `resultinCr`/`resultinM` rows Revenue/Net Profit/EPS/OPM), later `403` |

Conclusion: BSE is **not reliable** as an automated fallback from this environment and is
disabled by default (`EngineOptions::enableBseFallback=false`). `BSEProvider` implements the
three routes above, respects the same retry/status semantics and honestly reports
`AccessRestricted` on 403. When explicitly enabled with a non-empty `StockDataRequest::
bseScripCode` and a non-index symbol, the engine uses BSE only as a **shareholding-listing
fallback** when NSE's listing is unusable; BSE rows do not carry SHP XBRL categories. Because
no verified BSE quote endpoint exists, BSE never fills quote prices (it can only append an
explanatory note to an unusable NSE quote). SEC/EDIFAR and paid NSE Data & Analytics feeds
(SFTP/Infofeed, API Management Portal) were out of scope: they require subscriptions and are
never accessed.

## 10. Not implemented / known gaps

- AGM/EGM, voting results, SAST, related-party transactions, investor complaints, circulars,
  IPOs, ETFs: no working JSON route found in probing.
- Credit-rating route is not symbol-filterable server-side (client-side filter).
- Corporate actions, board meetings are recent-window only (20 rows); event calendar gives older history.
- Derivatives history (`foCPV`) and index history are not wired into the typed model.
- No PDF text extraction from annual reports / filings (links and sizes only).
- Intraday history beyond the current/last session (1-day chart; 5-day flag returned 404).
- Market status / indices / FIIDII / bulk deals endpoints probed but not integrated into `StockData`.
