# Groww broker adapter

Groww **Trading API v1** integration for Venom Candle. The adapter translates
Groww REST market data into the source-neutral `vc` types, so chart code never
sees a Groww payload.

```
GrowwAdapter    BrokerAdapter implementation (subscriptions, history, options,
                REST fallback, credentials, catalog)
GrowwRest       HTTP endpoints, request bodies, envelope decoding
GrowwProtocol   exchange/segment helpers, IST dates, interval selection,
                instrument CSV parser, login checksum
```

Shared transport, pacing, depth normalization and secret wiping come from
`brokers/common`; this folder contains only Groww-specific knowledge.

## Data coverage

| Feature | Groww source | Notes |
|---|---|---|
| Live ticks | `GET /v1/live-data/ltp` | Paced batches of up to 50 `NSE_SYMBOL` keys |
| Session close | `GET /v1/live-data/ohlc` | One extra batch request until every symbol has a previous close |
| Depth | `GET /v1/live-data/quote` | Five real levels per side; primary subscription only |
| Intraday history | `GET /v1/historical/candles` | Native `1/2/3/5/10/15/30minute`, `1hour`, `4hour` |
| Daily history | same endpoint | `1day`, `1week`, `1month` |
| Other timeframes | local re-bucket | From the nearest smaller native interval |
| Option contracts | public instrument CSV | `NSE`, `BSE`; `CASH` / `FNO` segments |
| Option quotes / OI / Greeks | `GET /v1/option-chain/...` | LTP, OI, volume, delta, gamma, theta, vega, rho, IV |
| REST quote fallback | `GET /v1/live-data/ltp` | 50 instruments per request |
| Authentication | `POST /v1/token/api/access` | Bearer access token, approval checksum or TOTP |

Order placement, portfolio, funds and other trading APIs are intentionally out
of scope. This adapter is market-data only.

## Why REST polling instead of the push feed

Groww's live *push* feed is NATS over WebSocket: clients connect with an
nkeys/Ed25519 signed nonce, and messages are protobuf frames. Re-implementing
that handshake correctly (and keeping it compatible) would add a large
crypto/session/protobuf surface to a market-data adapter.

This adapter therefore uses Groww's documented **REST live-data endpoints** and
polls them within the published rate limits. Consequences:

- Ticks are sampled, not tick-by-tick. Freshness is bounded by pacing (below).
- The adapter does not claim `supportsReconnect` or a binary protocol.
- LTP polling is cheap (50 symbols per request); depth is refreshed for the
  primary subscription only because `/quote` is one symbol per request.

`capabilities()` still reports `supportsLiveTicks`, `supportsMarketDepth` (5/5),
`supportsOptionsChain`, `supportsGreeks` and `supportsRestQuotes`, because those
are exactly what the host receives.

### Polling budget

Groww allows **10 Live Data requests/second and 300/minute**. The LTP, OHLC
and quote endpoints share that bucket, and one pacer
(`rest_quote_request_spacing_ms`, default 120 ms ≈ 8.3 req/s) covers all of
them.

With 50 symbols per LTP request, that is roughly **420 fresh symbols/second**.
The documented subscription ceiling is 1 000 instruments, so a full pass takes
about 2.4 seconds; smaller watchlists update on every pass. The first pass over
a batch also issues one OHLC request to fill its previous close, then only LTP
is polled. Depth for the primary subscription refreshes every
`depth_refresh_interval_ms` (default 1 500 ms).

## Credentials

`credentials.json` is per-broker and git-ignored. Use
`credentials.example.json` as the template:

```json
{
  "api_key": "YOUR_GROWW_API_KEY",
  "api_secret": "YOUR_GROWW_API_SECRET",
  "access_token": "",
  "totp_secret": "",
  "user_id": ""
}
```

Supply either:

1. a daily `access_token` (used directly as `Authorization: Bearer <token>`), or
2. an `api_key` plus `api_secret` (approval flow) and let `connect()` mint one:

   ```
   timestamp = epoch seconds
   checksum  = SHA-256(api_secret + timestamp)
   POST https://api.groww.in/v1/token/api/access
        Authorization: Bearer <api_key>
        {"key_type":"approval","checksum":"...","timestamp":"..."}
   ```

3. or an `api_key` plus `totp_secret` (TOTP flow):

   ```
   POST https://api.groww.in/v1/token/api/access
        Authorization: Bearer <api_key>
        {"key_type":"totp","totp":"123456"}
   ```

The token response is accepted as `token`, `access_token` (top level or inside
`payload`). Tokens are stored in memory only; secrets are never logged and are
wiped on shutdown. `GET /v1/user/detail` is called only when
`validate_token_on_connect` is true.

The host can also configure the adapter directly:

```cpp
vc::brokers::GrowwConfig config;
config.credentials.apiKey = "...";
config.credentials.apiSecret = "...";
vc::brokers::GrowwAdapter adapter(config);
if (!adapter.connect())
    std::cerr << adapter.lastCredentialError() << '\n';
```

## Symbols

Groww's stable instrument key is `groww_symbol`:

```
NSE-RELIANCE
NSE-NIFTY-25Sep25-24650-CE
NSE-NIFTY-25Sep25-FUT
```

The adapter resolves an incoming `vc::Instrument` by, in order:

1. `instrument.id` as a `groww_symbol`,
2. `EXCHANGE:TRADING_SYMBOL`,
3. `trading_symbol` alone,
4. normalized underlying (`RELIANCE`, `NIFTY 50`, `NSE:BANKNIFTY`, ...).

Equity and index rows use the `CASH` segment; futures and options use `FNO`.
The public master is downloaded from
`https://growwapi-assets.groww.in/instruments/instrument.csv` and cached for 24
hours under the per-user broker-master cache.

## History

```
GET /v1/historical/candles
    ?exchange=NSE
    &segment=CASH
    &groww_symbol=NSE-RELIANCE
    &start_time=2026-01-01 00:00:00      # IST wall clock
    &end_time=2026-01-26 00:00:00
    &candle_interval=1minute
```

Response rows are `[timestamp, open, high, low, close, volume, open_interest]`.
Groww's per-request caps are 30 / 90 / 180 days depending on the interval; the
adapter chunks with a one-day safety margin (29 / 89 / 179 days):

| Chart timeframe | Requested interval | Days per request |
|---|---|---|
| 1m, 2m, 3m, 5m | `1minute` … `5minute` | 29 |
| 10m, 15m, 30m | `10minute` … `30minute` | 89 |
| 1h, 4h, 1d, 1w, 1M | `1hour` … `1month` | 179 |

`chooseResolution()` never requests sub-minute data and picks the nearest lower
native interval for unsupported timeframes; the adapter then re-buckets with
`brokers/common/HistoryUtils`. All history runs on a worker thread with a pacer
and generation-scoped cancellation, so `requestHistory()` returns immediately.

## Options and Greeks

Contracts come from the instrument master (`instrument_type` `CE` / `PE`,
`expiry_date`, `strike_price`, `lot_size`). Quotes and analytics come from:

```
GET /v1/option-chain/exchange/NSE/underlying/NIFTY?expiry_date=2025-09-25
```

Each strike carries `CE` and `PE` nodes with `ltp`, `open_interest`, `volume`,
`trading_symbol` and `greeks { delta, gamma, theta, vega, rho, iv }`. The adapter
publishes `OptionQuoteUpdate` rows keyed by `underlying.cacheKey()`, plus
`OptionGreeks` updates when the provider supplies them. Missing fields stay
absent; nothing is synthesized.

## Build

The target is self-registering (`VC_REGISTER_BROKER`), so it is built as an
object library (`groww_objects`) and exposed through the `groww` interface
target. That keeps the registration constructor in the final executable instead
of an unreferenced static-archive member.

From the aggregate build:

```cmake
add_subdirectory(brokers)
target_link_libraries(your_app PRIVATE venom_brokers)
```

Standalone:

```bash
cmake -S brokers/groww -B build/groww -G Ninja \
      -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64
cmake --build build/groww
```

Dependencies: C++20 compiler, libcurl, OpenSSL (TLS and the login checksum),
Threads, and the vendored `nlohmann::json`. The gather/aggregate build supplies
`venom_broker_common` and `venomcandle_core`.

## Tests

Protocol tests need no network or credentials:

```bash
cmake -S brokers/groww -B build/groww -G Ninja \
      -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 -DGROWW_BUILD_TESTS=ON
cmake --build build/groww
ctest --test-dir build/groww --output-on-failure
```

Covered: exchange/segment aliases, Groww symbol keys and URL encoding, IST date
round-trips, interval selection and day caps, strike/underlying normalization,
SHA-256 checksum, and the instrument-master CSV parser (including BOM and
skipped rows).

## Rate limits and failure behaviour

| Operation | Pace | Notes |
|---|---|---|
| LTP / OHLC / quote | `rest_quote_request_spacing_ms` (120 ms) | Shared 10 req/s bucket |
| History | `history_request_spacing_ms` (200 ms) | One retry per chunk with a 1.5 s cooldown |
| Option chain | `option_chain_request_spacing_ms` (300 ms) | One request per expiry |

Requests carry `Accept: application/json`, `X-API-VERSION: 1.0` and, when
authenticated, `Authorization: Bearer <access_token>`. Non-2xx responses,
transport errors and `status: FAILURE|ERROR` envelopes become diagnostics that
never include secrets. Cancellation and shutdown abort in-flight requests and
drop queued work.

## Known limitations

- **Sampled ticks.** REST polling cannot reproduce tick-by-tick prints; see the
  polling budget above. The native NATS push feed is not implemented.
- **Depth is primary-only.** `/v1/live-data/quote` is one symbol per request, so
  full 5-level depth is refreshed for the most recent subscription rather than
  the whole watchlist.
- **Exchanges.** The current instrument master publishes `NSE` and `BSE` rows;
  `MCX` is not advertised by Groww's cURL endpoints and is not claimed here.
- **Token lifetime.** Groww access tokens are daily. Re-run `connect()` /
  `generateAccessToken()` when the token expires.
- **Historical ticks.** Groww does not expose historical tick data through
  these endpoints; `supportsHistoricalTicks` is false.
