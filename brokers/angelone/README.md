# Angel One (SmartAPI) broker adapter

Self-contained, portable **C++20** broker component for Venom Candle. Implements
`vc::brokers::BrokerAdapter` (`brokers/include/brokers/BrokerAdapter.h`) using
Angel One **SmartAPI**. Historical candles come from the **REST** API via
**libcurl**; live market data comes from the **SmartStream V2 WebSocket** API
via a portable **Boost.Beast** transport. Broker messages are translated into
source-neutral `vc` types (`vc::Candle`, `vc::Tick`, `vc::MarketDepthLevel`,
`vc::OptionQuoteUpdate`, `vc::OptionGreeks`, `vc::Instrument`); **no `vc` type
is redefined** and nothing is added to `VenomCandleChartingLib/`.

- **Broker id:** `angelone`
- **Display name:** `Angel One`
- **Logo:** `brokers/angelone/logo.svg` (official Angel One logo; `logoPath()`
  returns the workspace-relative path above)

> No credentials, tokens, or secrets are hardcoded. The host supplies all
> authentication; nothing sensitive is logged.

---

## Official API documentation (checked)

- SmartAPI introduction, **root endpoint `https://apiconnect.angelone.in`**,
  required headers, response envelope `{status,message,errorcode,data}`:
  <https://smartapi.angelbroking.com/docs> and
  <https://smartapi.angelbroking.com/docs/ResponseStructure>
- **Authentication / login** (`loginByPassword`, `generateTokens`, TOTP,
  `jwtToken`/`refreshToken`/`feedToken`):
  <https://smartapi.angelbroking.com/docs/User>
- **Historical candles** `POST /rest/secure/angelbroking/historical/v1/getCandleData`,
  intervals, per-request max days, `fromdate`/`todate`, exchanges:
  <https://smartapi.angelbroking.com/docs/Historical>
- **Historical open interest** `POST .../historical/v1/getOIData`:
  <https://smartapi.angelbroking.com/docs/Historical>
- **WebSocket Streaming 2.0** `wss://smartapisocket.angelone.in/smart-stream`,
  auth headers, heartbeat `ping`/`pong`, JSON request contract, **binary
  little-endian response** layout, subscription limits, reconnect:
  <https://smartapi.angelbroking.com/docs/WebSocket2>
- **Option Greeks** `POST /rest/secure/angelbroking/marketData/v1/optionGreek`
  `{name,expirydate}` → `delta,gamma,theta,vega,impliedVolatility` (NSE only):
  <https://smartapi.angelbroking.com/docs/OptionGreeks>
- **Instruments / scrip master**
  `GET https://margincalculator.angelone.in/OpenAPI_File/files/OpenAPIScripMaster.json`,
  `POST /rest/secure/angelbroking/order/v1/searchScrip` `{exchange,searchscrip}`,
  symbol fields, `token`, `exch_seg`, `instrumenttype`, `expiry`, `strike`:
  <https://smartapi.angelbroking.com/docs/Instruments>
- **Market quote snapshot** `POST /rest/secure/angelbroking/market/v1/quote`
  `{mode,exchangeTokens}`: <https://smartapi.angelbroking.com/docs/MarketData>
- **Rate limits** (403 on exceed; per client code). `getCandleData`:
  **2 req/s, 40 req/min, 2000 req/hour**; `optionGreek`: **1 req/s**; order APIs
  9/s; etc.: <https://smartapi.angelbroking.com/docs/RateLimit>
- **WebSocket order status** (not used here):
  <https://smartapi.angelbroking.com/docs/WebSocketOrderStatus>
- Official reference SDKs (message layout cross-check):
  <https://github.com/angel-one/smartapi-python> (`smartWebSocketV2.py`,
  `smartConnect.py`)

---

## Dependencies

C++20 toolchain. Link the Venom Candle charting library (`venomcandle_core`)
and add `brokers/include/` + `VenomCandleChartingLib/src/` to the include path
(see `brokers/README.md`).

| Dependency | Purpose | Notes |
|---|---|---|
| **libcurl** | All REST (history, instrument lookup, login, Greeks, scrip master) | `find_package(CURL)`; system package `libcurl4-openssl-dev` / `libcurl-devel` / MSYS2 `mingw-w64-ucrt-x86_64-curl` |
| **Boost.Beast + Boost.Asio** | Portable WebSocket (`wss`) transport | **Header-only**; `find_package(Boost)`. On Windows also link `ws2_32 mswsock bcrypt`; on Unix `pthread`. No platform-specific adapter code. |
| **OpenSSL** | TLS for `wss` (and libcurl) | `find_package(OpenSSL)`; system CA bundle used by default; override `webSocketTlsCaPath`. |
| **Threads** | Worker threads | `find_package(Threads)`. |
| **nlohmann::json** | JSON parsing/serialization | **Vendored** at the project root under `third_party/nlohmann/json.hpp` (v3.11.3, MIT). |

### Build this component standalone

```sh
cmake -S brokers/angelone -B build/angelone \
      -DVENOM_CANDLE_ROOT=. \
      -DANGELONE_BUILD_TESTS=ON
cmake --build build/angelone
ctest --test-dir build/angelone --output-on-failure
```

### Add to a host

```cmake
add_subdirectory(brokers/angelone)          # after venomcandle_core is defined
target_link_libraries(your_app PRIVATE angelone)
```

or build the aggregate `brokers/` directory and link `venom_brokers` (shared
transport plus every compiled adapter). The Angel One component now uses the
generic transport in `brokers/common/`; it retains only SmartAPI endpoints,
authentication, and the SmartStream decoder. Link `venom_broker_common`
transitively; vendored JSON needs no extra link.

---

## Authentication configuration

All authentication is **host-supplied**; nothing is hardcoded or persisted.
`AngelOneCredentials`:

```cpp
struct AngelOneCredentials {
    std::string apiKey;       // SmartAPI app key -> X-PrivateKey / x-api-key
    std::string clientCode;   // Angel One trading account id -> x-client-code
    std::string jwtToken;     // Bearer JWT -> Authorization / x-... (WS Authorization)
    std::string refreshToken; // optional, for token renewal
    std::string feedToken;    // SmartStream feed token -> x-feed-token
};
```

Supply credentials in one of two ways:

1. **Pre-obtained tokens.** If your host already ran Angel One login, pass
   `apiKey`, `clientCode`, `jwtToken`, `refreshToken`, `feedToken` via
   `AngelOneConfig::credentials` or `setCredentials(...)`. SmartStream then
   sends `Authorization: Bearer <jwtToken>`, `x-api-key`, `x-client-code`,
   `x-feed-token` headers (official WebSocket2 contract). REST sends
   `Authorization: Bearer <jwtToken>`, `X-PrivateKey`, plus `X-UserType: USER`,
   `X-SourceID: WEB`, `X-ClientLocalIP`, `X-ClientPublicIP`, `X-MACAddress`
   (configure the latter three; non-secret).
2. **Let the adapter log in.** `connect()` reads `totp_secret`, generates the
   current six-digit RFC 6238 code locally, and calls
   `POST /rest/auth/angelbroking/user/v1/loginByPassword`
   `{clientcode,password,totp}`. It stores returned
   `jwtToken`/`refreshToken`/`feedToken`; the password and generated code are
   **not** stored or logged. `renewToken()` calls
   `POST /rest/auth/angelbroking/jwt/v1/generateTokens` `{refreshToken}`.
   Read secrets from env vars / a secrets manager — see `examples/`.

### `credentials.json` (local, git-ignored)

Every broker folder ships a valid, empty `credentials.json`; copy
`credentials.example.json` when starting fresh. Real values must never be
committed (`brokers/.gitignore` ignores `*/credentials.json`).

Instrument masters use the shared broker-neutral disk cache for 24 hours.
Cache files are separated by broker ID under the user's local cache directory,
so a successful Angel One download is reused across app launches and other
broker caches remain independent. If a daily refresh fails, the most recent
cached master remains available as an offline fallback.

| Field | Required | Meaning |
|---|---|---|
| `api_key` | yes | SmartAPI app key → `X-PrivateKey` / `x-api-key` |
| `client_code` | yes | Angel One trading account id (`client_id` accepted as alias) |
| `jwt_token` | no* | Bearer JWT from login |
| `refresh_token` | no | Token renewal |
| `feed_token` | no* | SmartStream feed token |
| `password` | no | Only used by `connect()` when tokens are absent; wiped after login |
| `totp_secret` | no | Base32 authenticator secret; used locally to generate a fresh code at login |
| `client_local_ip`, `client_public_ip`, `mac_address` | no | Non-secret SmartAPI client headers |
| `rest_base_url`, `websocket_url`, `scrip_master_url`, `default_exchange` | no | Endpoint overrides |

Keys also accept Angel One's native camelCase names (`apiKey`, `clientcode`,
`jwtToken`, `refreshToken`, `feedToken`, `webSocketUrl`, …) so a
`loginByPassword` response can be pasted in directly. Unknown keys are ignored.

\* `connect()` performs a password+TOTP login when `jwt_token`/`feed_token` are
missing. In that flow, `password` and `totp_secret` are needed. Angel One has
no `api_secret` field.

```cpp
vc::brokers::AngelOneAdapter adapter(config);
if (!adapter.loadCredentials("brokers/angelone/credentials.json")) {
    // adapter.lastCredentialError() never contains secret values
}
if (!adapter.connect()) { /* login/validation failed */ }
// ... register with BrokerManager, chart.setMarket(...) ...
adapter.disconnect();  // close the live transport (subscriptions stay registered)
adapter.shutdown();    // join worker threads; no callbacks afterwards
```

`loadCredentials` is safe to call before or after registration; it applies the
endpoints/identity headers and (re)starts the socket only when needed.

Never commit credentials. Clear secrets from memory when your process no longer
needs them; call `connection->clearDataCallbacks()`, `shutdown()`, and
`BrokerManager::remove()` before destroying charts/adapters.

### Endpoints (overridable; official defaults)

`AngelOneConfig::restBaseUrl` = `https://apiconnect.angelone.in`;
`webSocketUrl` = `wss://smartapisocket.angelone.in/smart-stream`;
`scripMasterUrl` = `https://margincalculator.angelone.in/OpenAPI_File/files/OpenAPIScripMaster.json`.

---

## Supported data

### History (`requestHistory`, REST `getCandleData`, libcurl)

- **Async:** returns promptly; callback invoked once on a background thread with
  the **request `generation` passed back unchanged**.
- **`vc::MarketHistory`**: `candles` (OHLCV `vc::Candle`, `openTime` =
  Unix epoch **nanoseconds UTC**, converted from Angel One's ISO-8601 +05:30
  timestamps), `success=false` on any failure, `ticks` left empty (Angel One
  candle API returns bars, not trade prints).
- **Timeframes.** Angel One native intervals map 1:1:
  `ONE_MINUTE`(60s), `THREE_MINUTE`(180), `FIVE_MINUTE`(300), `TEN_MINUTE`(600),
  `FIFTEEN_MINUTE`(900), `THIRTY_MINUTE`(1800), `ONE_HOUR`(3600),
  `ONE_DAY`(86400). Other `vc::Timeframe`s **≥ 1 minute** are fetched on the
  finest native interval shorter than requested and **re-bucketed** client-side
  (epoch-aligned `bucketStart`, merged OHLCV). Sub-minute timeframes return
  `success=false`. (See limitation notes.)
- **Chunking.** Angel One's official **max days per request** are recorded per
  interval, but each request is capped one day below that limit. This margin
  accounts for inclusive endpoints and minute-precision `fromdate`/`todate`;
  initial-history windows and subsequent chunks both use the reduced cap.
  Results are merged,
  sorted, deduplicated. **Rate-limited** to **≤ 2 req/s** (`historyRequestSpacingMs`,
  default 500ms) for `getCandleData`.
- **Instrument.** `vc::Instrument::id` is Angel One **`symboltoken`**;
  `exchange` maps NSE/NFO/BSE/BFO/MCX/NCX/CDE; `symbol` is Angel One trading
  symbol. If `id` empty, token is resolved with **libcurl**
  `POST /rest/secure/angelbroking/order/v1/searchScrip`. `request.symbol`
  falls back; `request.afterTime` is an **inclusive** `fromdate` boundary.
- **Cancellation.** `unsubscribe(generation)` cancels pending/queued history
  for that generation and aborts in-flight HTTP; no callback for cancelled or
  shutdown requests.
- **History diagnostics.** Non-cancelled history failures are written to
  `stderr` (visible in the launching command prompt), including instrument,
  timeframe, requested chunk, HTTP/provider error, or token-resolution failure.

### Live (`subscribeLive`, SmartStream V2 WebSocket)

- **Async.** Callbacks on a dedicated transport thread; `vc::Tick` passed by
  value; **no per-tick heap**; no unbounded history. **generation passed back
  unchanged.**
- **Symbol-only** `subscribeLive(symbol,...)` uses `defaultExchange` (NSE) and
  resolves token async; **`subscribeLive(vc::Instrument,...)`** (what
  `Chart::setMarket` calls) uses `Instrument::exchange` + **`Instrument::id`
  (stable `symboltoken`)**, async `searchScrip` when empty. `Instrument::id` is
  not rewritten.
- **`vc::Tick`** per update: `timestamp` = exchange epoch **ms → ns UTC**
  (fallback last-traded-ts / receipt), `price` = LTP (paise ÷100; **currency
  segments ÷10000000** per official doc), `quantity` = last-traded-quantity
  (0 in LTP-only mode), `side = Unknown` (SmartStream V2 carries **no aggressor
  side**), `sequence` = exchange `sequenceNumber` when available (**not**
  available for index feeds). Exact-duplicate re-delivery is dropped. **NOTE:**
  Angel One streams **snapshots, not discrete per-trade prints**; a snapshot may
  follow an OI/book change without a new trade. See *Limitations*.
- **Mode.** Snap Quote **mode 3** (`webSocketMode`; also LTP 1 / QUOTE 2 /
  **DEPTH-20 mode 4** parsed). One mode per token per official recommendation.
- **Exchange types** mapped: nse_cm 1, nse_fo 2, bse_cm 3, bse_fo 4, mcx_fo 5,
  ncx_fo 7, cde_fo 13.
- **Market depth.** Complete snapshot via `publishMarketDepth`. Mode 3 →
  **best-five** (5 bid + 5 ask, ordered as sent, combined); mode 4 →
  **depth-20** (20+20). Bids `{price,size,0}`, asks `{price,0,size}`; full book
  replaces previous. Reusable scratch buffer; span valid only during callback.
- **Options.** On option tokens (NSE F&O `CE`/`PE`, `OPTIDX`/`OPTSTK`, …) mode-3
  open interest → `vc::OptionQuoteUpdate` (`contract` =
  underlying + expiry + strike + right; `ltp`, `openInterest`) via
  `publishOptionQuote`. **Contract parsing** from Angel One symbol
  `<UNDERLYING><DDMMMYY><STRIKE><CE|PE>` + scrip-master `expiry`/`strike`.
  **Expiry** converted to epoch ns at **15:30 IST == 10:00 UTC** on expiry day.
  **`OptionContractKey::underlying`** = `exchange:underlyingName`
  (== `Instrument::cacheKey()` style; pass an explicit `underlyingKey` where the
  host knows the underlying token).
- **Option Greeks.** `requestOptionGreeks(underlying, expiryDDMMMYYYY,
  underlyingKey)` → async REST `optionGreek` → `publishOptionQuote`
  (`delta/gamma/theta/vega/impliedVolatility`; no LTP in this API) **and**
  `publishOptionGreeks`. Angel One Greeks are **NSE-only**. `rho` not provided.
  Requests are paced at one per second as required by SmartAPI. The terminal
  queries NSE expiries only; BSE option contracts therefore have no Angel One
  Greek values and their UI cells remain blank.
- **Helpers.** `registerInstrument`, `lookupInstrument` (libcurl `searchScrip`),
  `refreshInstrumentCatalog` (scrip master, libcurl), `instruments()`.
  `publishStrikeLtp`/`publishStrikeData` are available on the base; this adapter
  emits option-chain + Greeks streams.

### WebSocket protocol (official, implemented)

- URL `wss://smartapisocket.angelone.in/smart-stream`.
- Auth headers `Authorization`, `x-api-key`, `x-client-code`, `x-feed-token`.
- Subscribe/unsubscribe JSON `{correlationID, action(1/0), params:{mode,
  tokenList:[{exchangeType,tokens[]}]}}`; duplicate/unknown tokens ignored
  server-side; failed sub requests don't affect existing feeds.
- **Heartbeat:** text `ping` every `heartbeatSeconds` (default 30; official
  30s); server `pong`; protocol-level ping auto-answered.
- **Reconnect:** automatic exponential backoff (cap `reconnectMaxMs`, jitter),
  **re-subscribe all active tokens on reconnect** read fresh from current
  subscriptions; **cancelled/unsubscribed tokens are never revived**.
- **Binary little-endian** packets; 25-byte null-padded token; LTP packet 51 B,
  quote 123 B, snap-quote 379 B; best-five 10×20 B at offset 147; mode-4
  depth-20 43+200+200 B. Short/malformed packets ignored.
- **Subscription limits:** **1000 tokens per WebSocket session** (official);
  counted per token+mode; duplicates ignored; **mode-4 depth limited to
  exchangeType=1** + separate quota in SDK; **up to 3 concurrent connections
  per client code** (official); unsubscribing unknown tokens ignored.
  The adapter enforces the 1,000 distinct-token cap across every feature. The
  terminal reserves available slots for the configured index spot feeds, then
  distributes remaining option tokens across selected near-the-money
  contracts and expiries. Selection uses the nearest listed strike to live
  spot as ATM and recenters after the underlying moves by roughly one strike
  interval. Before a spot tick is available (for example, before market open),
  it falls back to the middle of the listed strikes. The adapter remains the
  final guard when other windows or the primary chart are already consuming
  slots.
- **Auth errors** on upgrade: HTTP 401 + `x-error-message`
  (`Invalid Header - Invalid Auth token` / `Invalid Client Code` / `Invalid API
  Key` / `Invalid Feed Token`); transport then reconnects.

---

## Threading, cancellation, shutdown

- `requestHistory` never blocks; callback once, async. `unsubscribe(generation)`
  **stops all further callbacks** for that generation (history + live), cancels
  pending HTTP, sends WS unsubscribe, is `noexcept`, and reconnects **never
  revive cancelled subscriptions**. Live callbacks recheck active state before
  invoking; no callback after `unsubscribe` returns (an already-running callback
  may finish).
- **`shutdown()`** (also called by destructor; `BrokerManager::remove` does
  **not**): marks shutdown, cancels in-flight REST, drops queued work, stops
  transport, joins threads, then no callbacks. **Safe to call after charts are
  gone; call `connection->clearDataCallbacks()` first.** No callbacks after
  `shutdown` returns. Keep the adapter alive while any chart/connection uses it
  (`BrokerManager` is non-owning).
- Locking: subscriptions/registry/cancellation under `std::mutex`; WS staged
  sends posted to single transport thread; callbacks invoked **without** holding
  locks; callback copies taken under lock.
- **Efficiency:** no unbounded tick history; `vc::Tick` by value; the live
  hot path reuses a key buffer, subscription scratch list, and depth buffer
  (no per-packet allocation) and invokes the callback without copying
  `std::function`; instrument metadata is stored behind `shared_ptr<const>` so
  packet handling never deep-copies strings. REST uses one thread-local libcurl
  handle (keeps connection/TLS caches across history chunks), `Accept-Encoding`,
  and TCP keep-alive. Scrip-master refresh builds a lightweight
  `EXCHANGE:SYMBOL → token` index so token resolution avoids `searchScrip`
  round-trips. One REST worker (history serialized) + rate limiting.

---

## Host integration

See [`examples/host_integration.cpp`](examples/host_integration.cpp): reads
secrets from env, `BrokerManager::add`, `BrokerManager::connection("angelone")`,
`Chart::setMarket(instrument, connection)`, wires `BrokerDataCallbacks`
(`optionQuote`, `optionGreeks`, `strikeLtp`, `strikeData`, `marketDepth`) to the
chart's `update*` methods, `clearDataCallbacks()`, `shutdown()`, `remove()`.

```cpp
vc::brokers::AngelOneAdapter angelOne(config);
angelOne.loadCredentials("brokers/angelone/credentials.json"); // git-ignored
angelOne.connect();                                   // tokens or one login
vc::brokers::BrokerManager brokers; brokers.add(angelOne);
auto* src = brokers.connection("angelone");
vc::Chart chart(vc::ChartConfig{.symbol="RELIANCE", .timeframe=vc::Timeframe::minutes(1)});
// ... wire BrokerDataCallbacks on src ...
chart.setMarket(instrument, *src);                    // history + live
// ... run ...
src->clearDataCallbacks(); angelOne.disconnect(); angelOne.shutdown(); brokers.remove("angelone");
```

The chart itself is thread-safe for `update*` from broker callback threads; see
`VenomCandleChartingLib/docs/broker-integration.md`.

---

## Limitations

- **Snapshots, not per-trade prints.** SmartStream V2 publishes latest-trade
  snapshots per token; discrete aggressor side is unavailable. `vc::Tick`
  `side=Unknown`. Sequence gaps across reconnect can't be fully reconstructed;
  `sequence` provided when available. Chart candle volume reflects emitted
  quantities; hosts needing exact trade-by-trade should treat `sequence`.
- **No sub-minute history.** Angel One historical starts at ONE_MINUTE.
- **Re-bucketing** for non-native timeframes is epoch-aligned; daily+ rebucket
  uses UTC-day alignment, which can differ from exchange-session day boundaries.
- **Full history** isn't infinite: Angel One needs `fromdate`; empty `afterTime`
  fetches a trailing window of `interval.maxDaysPerRequest` (configurable
  `historyMaxDaysDefault`). Older data needs explicit chunking by the host.
- **Historical request timezone** assumed **IST** (+05:30) for naive
  `fromdate`/`todate`; responses carry explicit `+05:30`. Verify against current
  official docs for non-Indian segments.
- **Option stream contract** parsed from symbol + scrip master; `rho` not
  provided; stream carries no Greeks (use `requestOptionGreeks`); Greeks REST is
  **NSE-only**. **Expiry** normalized to 15:30 IST. `underlyingKey` default
  `exchange:name`.
- **Scrip-master `strike`** observed scaled ×100 in Angel One's JSON; this
  adapter derives strike from the **symbol** (unscaled) and does not use that
  field; `optionGreek` REST `strikePrice` is unscaled. Verify against current
  official docs.
- **Mode-4 depth-20** parsing follows official SDK; core docs table lists modes
  1–3; mode 4 carries no live trades; restricted exchange (nse_cm) per SDK;
  quota separate. Default uses mode 3.
- **Index feeds:** exchange `sequenceNumber` unavailable; timestamp fallback.
- **Currency** price scaling (÷10000000) applied for NCX/CDE per official note;
  not exhaustively verified against a live feed.
- **Rate limits** enforced for `getCandleData` (2/s) here; overall 403 handling
  reports `success=false`; no automatic 403 retry storm. `optionGreek` 1/s.
- **`X-ClientLocalIP/PublicIP/MACAddress`** are passed through; supply real
  values; `X-UserType=USER`, `X-SourceID=WEB`.
- **Order/account APIs are out of scope** (this component only implements
  market data + instrument lookup + login/token renewal). `getOIData`,
  `marketQuote`, etc. are exposed on the REST helper.
- **Timestamps** require valid ISO-8601/Angel One formats; malformed dropped.
- **TLS** verifies peers by default; `webSocketTlsVerifyPeer=false` /
  `webSocketTlsCaPath` for custom CA (not recommended for production).

## Building & testing

C++20. `-Wall -Wextra -Wpedantic`. Tests (`ANGELONE_BUILD_TESTS=ON`):
`angelone_protocol` (offline binary/timestamp/symbol checks),
`angelone_adapter` (contract/threading-safety, no network). **Live use requires
Angel One SmartAPI access**: a trading account, an API key/app, login
credentials + Base32 TOTP secret, `jwtToken`, `feedToken`, and (recommended) `searchScrip`
token resolution; real feeds additionally require market-data permissions and
network access to `apiconnect.angelone.in`, `smartapisocket.angelone.in`, and
`margincalculator.angelone.in`. No live network test is run in CI here.
