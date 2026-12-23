# Test report (actual executed results)

## Environment

- OS: Windows (PowerShell; project root `D:\Project\quant\nse_historical`)
- Toolchain: MSYS2 UCRT64 `g++ (Rev3, Built by MSYS2 project) 16.2.0`, CMake `4.4.3`,
  Ninja `1.13.2`
- Dependencies found by pkg-config: `libcurl 8.22.0`, `zlib 1.3.2`, `sqlite3 3.53.4`
  (`STOCKDATA_HAVE_SQLITE=1`)
- Tests are completely offline: `FakeTransport` responses plus 29 saved real fixtures under
  `tests/fixtures/` and synthetic edge-case payloads. No network calls are made.

## Commands and observed output

A clean configure/build in a fresh directory (`build_verify`) produced zero compiler
warnings/errors across all 20 build steps, including both the normal test suite and the example.

```powershell
cmake -S . -B build_verify -G Ninja -DCMAKE_CXX_COMPILER=g++
cmake --build build_verify
build_verify\bin\stockdata_tests.exe
```

Actual output tail:

```
Tests: 50 | failed: 0 | check assertions: 2547 | failed assertions: 0 | elapsed: 347 ms
```

CTest (registered by `add_test(NAME stockdata_tests ...)`):

```
$ ctest --test-dir build_verify --output-on-failure
Test project D:/Project/quant/nse_historical/build_verify
    Start 1: stockdata_tests
1/1 Test #1: stockdata_tests ..................   Passed    0.36 sec

100% tests passed, 0 tests failed out of 1
Total Test time (real) =   0.37 sec
```

A final re-run of the same suite in the regular `build/` directory also passed:

```
Tests: 50 | failed: 0 | check assertions: 2547 | failed assertions: 0 | elapsed: 579 ms
```

(`build/test_output.txt` holds that latest regular-build output.)

## Coverage summary by test source

| File | Tests | Check assertions | Focus |
|---|---:|---:|---|
| `tests/test_http.cpp` | 14 | 158 | HTTP retries, timeouts, 429/Retry-After, 5xx, non-retryable statuses, malformed JSON handling hook, cancellation, dedup, 2xx-only cache, cache backends |
| `tests/test_parsers.cpp` | 13 | 1,191 | Util helpers, quote/intraday/history/archive/ZIP, announcements and dedupe, corporate actions/board/events/annual reports, credit/PIT/pledges, financial listings and merge, old and new XBRL (including banking taxonomy), SHP listing/grouping/XBRL, derivatives contract info/chain/quotes |
| `tests/test_engine_history.cpp` | 8 | 264 | History auto-split, UDIFF/legacy archive backfill, backfill failures/budget/disabled, empty/rate-limited/timeout/invalid/partial windows, earliest backward probing, financials pagination/XBRL limits, NSE shareholding + BSE fallback semantics |
| `tests/test_engine.cpp` | 15 | 934 | Engine option clamping/request defaults, symbol validation/normalization with zero network on invalid input, index-only path, full equity profile/progress/summaries, partial failure isolation/rate limit, intraday, cancellation, derivatives, individual derivatives functions (quotes/contracts/option chain independence, empty active-contract list), governance credit filtering, individual governance functions, default history range, memory/SQLite cache, BSE quote note |
| **Total** | **50** | **2,547** | |

## Requirement-to-test mapping (tests actually executed)

| Required scenario | Executed test(s) |
|---|---|
| Valid / invalid symbols, normalization | `engine_symbol_validation_normalization_and_no_network_failures`, `engine_options_clamping_and_request_defaults` |
| No history / empty history | `history_empty_rate_limited_timeout_invalid_and_partial_windows`, `fetch_stock_full_equity_profile_success_progress_and_summaries` (toggle off), `parse_historical_api_and_malformed_variants` |
| Timeout | `http_timeout_style_failure_then_success`, `history_empty_rate_limited_timeout_invalid_and_partial_windows` (timeout window), `http_transport_failure_retried_then_exhausted` |
| HTTP 429 / Retry-After | `http_429_retry_after_then_success`, `http_429_exhausted_marks_rate_limited`, `http_retry_after_parser_edge_cases`, `fetch_stock_partial_failure_isolation_and_rate_limit`, `history_empty_rate_limited_timeout_invalid_and_partial_windows` |
| HTTP 403 / non-retryable | `http_non_retryable_statuses_never_retried` (400/401/403/404/405/410 attempted once; 401/403 flagged restricted), `fetch_stock_partial_failure_isolation_and_rate_limit`, `history_empty_rate_limited_timeout_invalid_and_partial_windows` |
| Malformed JSON | `http_malformed_json_success_is_handled_by_parser`, `parse_historical_api_and_malformed_variants`, malformed cases in `parse_financial_listings_integrated_legacy_and_merge`, `parse_xbrl_instances_new_and_old_formats`, `parse_derivatives_contract_info_chains_and_quotes` |
| Missing fields / explicit zeros | `parse_quote_hdfcbank_fixture` (live-shape quote with `lastPrice` null/zero placeholders, explicit-zero quote), `parse_historical_api_and_malformed_variants`, option-chain legs/rows with missing strikes, `parse_xbrl_banking_taxonomy_concepts` (absent vs present) |
| Empty datasets | `parse_financial_listings_integrated_legacy_and_merge` (`{"data":[]}` valid empty), `history_empty_rate_limited_timeout_invalid_and_partial_windows`, `governance_credit_ratings_client_side_filter_and_identity_fallback` (no match -> Empty), `fetch_derivatives_individual_equity_custom_expiry_and_failures` |
| Partial failures / isolation | `fetch_stock_partial_failure_isolation_and_rate_limit`, `financials_pagination_xbrl_limit_and_failures`, `history_archive_backfill_failures_budget_and_disabled`, `history_empty_rate_limited_timeout_invalid_and_partial_windows` |
| Duplicate / revised filings and listings | `parse_financial_listings_integrated_legacy_and_merge`, `parse_xbrl_instances_new_and_old_formats`, `parse_shareholding_list_grouping_and_xbrl`, `parse_announcements_and_dedupe_synthetic` |
| Pagination | `financials_pagination_xbrl_limit_and_failures`, `parse_financial_listings_integrated_legacy_and_merge` (integrated page metadata and accumulated rows) |
| Retry exhaustion | `http_transport_failure_retried_then_exhausted`, `http_5xx_retried_then_success_and_exhaustion`, `http_429_exhausted_marks_rate_limited` |
| Progress and cancellation | `fetch_stock_full_equity_profile_success_progress_and_summaries`, `fetch_stock_cancellation_pre_set_and_mid_flight`, `http_cancellation_pre_set_and_mid_flight` |
| Caching (memory + SQLite) | `http_cache_hit_only_for_2xx`, `cache_memory_and_sqlite_roundtrip`, `engine_memory_cache_and_stale_flags`, `engine_sqlite_cache_persistence_and_unavailable_fallback` |
| Index symbols and derivatives | `fetch_stock_index_symbol_fetches_derivatives_only`, `fetch_derivatives_individual_equity_custom_expiry_and_failures`, `individual_derivatives_functions_fetch_only_requested_piece`, `parse_derivatives_contract_info_chains_and_quotes` |
| Individual direct-call methods | `individual_derivatives_functions_fetch_only_requested_piece` (quotes-only / contracts-only / option-chain-only with explicit and resolved expiry, invalid symbol, cancellation; asserts untouched endpoints receive zero calls), `individual_governance_functions_fetch_only_requested_dataset` (credit / PIT / pledge isolation, index and invalid-symbol handling) |
| BSE fallback scope | `shareholding_nse_success_and_bse_fallback_semantics`, `bse_quote_fallback_never_fabricates_quote` |

## Notes on specific regression fixes covered

- XBRL parsing uses local names, so namespace-prefixed live XML (`xbrli:`, `in-capmkt:`,
  `in-bse-shp:`) is parsed; the banking taxonomy extraction (`Income`,
  `ExpenditureExcludingProvisionsAndContingencies`,
  `ProfitBeforeExtraordinaryItemsAndTax`, `ProfitLossForPeriod`, EPS before extraordinary
  items, `Assets`, `CashAndBalancesWithReserveBankOfIndia`) is covered by
  `parse_xbrl_banking_taxonomy_concepts`.
- `parseQuote` / `parseIntraday` preserve incoming `DatasetMeta` fields (source URL,
  retrievedAt, cache/stale flags) and quote parsing prefers live `tradeInfo.lastPrice` when
  `metaData.lastPrice` is null/zero, while preserving explicit source zeros.
- SHP XBRL summary percentages stay as reported fractions (0.0126 = 1.26%); the fixture and
  tests assert no multiplication by 100.
- Option-chain `OptionChain::meta` mirrors `DerivativesData::chainMeta` (asserted in
  `parse_derivatives_contract_info_chains_and_quotes`).
- Integrated-filings pagination treats `{"data":[]}` as a valid empty page, not a parse
  failure; this fixed the earlier fixture/test mismatch and is asserted in
  `parse_financial_listings_integrated_legacy_and_merge`.

## Test framework / harness notes

- `tests/test_harness.h` provides `TEST(...)`, `CHECK`, `CHECK_EQ`, `CHECK_NEAR`,
  `CHECK_OPT_NEAR`, `CHECK_OPT` helpers and a summary; `tests/test_main.cpp` runs all registered
  tests in one process.
- `tests/test_engine_helpers.h` provides `FakeTransport` (substring URL routes, per-route
  canned responses, call counters), fixture/body builders and fast engine/HTTP options.
  `FakeTransport::routeCalls` returns `-1` for a never-registered substring; tests assert zero
  calls with `sawUrlContaining` or by registering a route.
- Fixtures (29 files) include ZIP bhavcopy archives, integrated/legacy XBRL instances (new and
  old formats, banking), SHP XBRL, NIFTY/HDFCBANK option data and all JSON listing payloads.

## Out-of-scope / not claimed

- No live network calls were made by the test executable. Live behaviour was exercised
  separately by the CLI runs recorded in `docs/live_runs/` (see README for the observed counts
  and exit codes).
- No test claims coverage of Windows MSVC, Linux or macOS toolchains; only the MSYS2 UCRT64
  build above was executed.
- BSE live reliability is not claimed or tested live; BSE provider logic is exercised offline
  with fake responses.
