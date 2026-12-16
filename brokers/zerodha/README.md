# Zerodha broker adapter

Zerodha **Kite Connect v3** integration for Venom Candle. The adapter translates
Kite REST responses and the Kite binary ticker into the source-neutral `vc`
types, so chart code never sees a Kite payload.

```
ZerodhaAdapter    BrokerAdapter implementation (subscriptions, history,
                  options, REST fallback, credentials)
ZerodhaRest       HTTP endpoints, request bodies, response decoding
ZerodhaProtocol   pure binary feed decoder, segment/date helpers, CSV parser
ZerodhaWebSocket  alias of the shared brokers/common WebSocketClient
```

Shared transport, pacing, depth normalization and secret wiping come from
`brokers/common`; this folder contains only Kite-specific knowledge.

## Data coverage

| Feature | Kite source | Notes |
|---|---|---|
| Live ticks | WebSocket `full` packet (184 B) | LTP, LTQ, ATP, volume, OHLC, OI, five depth levels |
| Depth | Full packet, 5 real levels per side | Each packet is a complete snapshot; no padding or invented levels |
| Intraday history | `GET /instruments/historical/:token/:interval` | Native `minute`, `3minute`, `5minute`, `10minute`, `15minute`, `30minute`, `60minute` |
| Daily history | same endpoint, `day` | Back to instrument inception |
| Other timeframes | local re-bucket | From the nearest smaller native interval |
| Option contracts | public instrument CSV | NSE, NFO, BSE, BFO, MCX, CDS, BCD |
| Option quotes / OI | `GET /quote` | LTP, OI, bid/ask snapshot; no Greeks |
| REST quote fallback | `GET /quote` | Up to 500 instruments per request |
| Authentication | Kite login + `POST /session/token` | `api_key`, `api_secret`, daily `access_token` |

Order placement, portfolio, funds and other trading APIs are intentionally out
of scope. This adapter is market-data only.

## Credentials

`credentials.json` is per-broker and git-ignored. Use
`credentials.example.json` as the template:

```json
{
  "api_key": "YOUR_KITE_API_KEY",
  "api_secret": "YOUR_KITE_API_SECRET",
  "access_token": "YOUR_DAILY_ACCESS_TOKEN",
  "request_token": "",
  "user_id": ""
}
```

Kite access tokens expire every day at **06:00 IST**. Either paste a fresh
`access_token`, or supply a `request_token` together with `api_secret` and let
`connect()` exchange it:

```
checksum = SHA-256(api_key + request_token + api_secret)
POST https://api.kite.trade/session/token
     api_key=...&request_token=...&checksum=...
```

The request token is obtained from the redirect URL after visiting
`loginUrl()` (`https://kite.zerodha.com/connect/login?v=3&api_key=...`). Kite has
no refresh-token endpoint, so a new login is required each trading day.

The host can also configure the adapter directly:

```cpp
vc::brokers::ZerodhaConfig config;
config.credentials.apiKey = "...";
config.credentials.accessToken = "...";
vc::brokers::ZerodhaAdapter adapter(config);
if (!adapter.connect())
    std::cerr << adapter.lastCredentialError() << '\n';
```

Secrets are never logged and are wiped on shutdown. `GET /user/profile` is only
called when `validate_token_on_connect` is true.

## Build

The target is self-registering (`VC_REGISTER_BROKER`), so it is built as an
object library (`zerodha_objects`) and exposed through the `zerodha` interface
target. That keeps the registration constructor in the final executable instead
of an unreferenced static-archive member.

From the aggregate build:

```cmake
add_subdirectory(brokers)
target_link_libraries(your_app PRIVATE venom_brokers)
```

Standalone:

```sh
cmake -S brokers/zerodha -B build/zerodha -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 \
      -DZERODHA_BUILD_TESTS=ON
cmake --build build/zerodha
ctest --test-dir build/zerodha --output-on-failure
```

Dependencies: C++20, libcurl, Boost.Beast/Asio, OpenSSL, Threads and the
vendored `nlohmann/json`.

## Live feed

One WebSocket connection is owned by the adapter. Kite allows **3000**
instruments per connection and three connections per API key;
`maxLiveSubscriptions()` reports the per-connection cap. The feed URL is:

```
wss://ws.kite.trade?api_key=<api_key>&access_token=<access_token>
```

Subscriptions are JSON text frames. The adapter subscribes in `full` mode so a
single stream carries price, OHLC, OI and five-level depth:

```json
{"a":"subscribe","v":[738561]}
{"a":"mode","v":["full",[738561]]}
```

Unsubscription uses `{"a":"unsubscribe","v":[...]}`. On reconnect the shared
transport asks the adapter for the current subscription list, so cancelled
instruments are not revived.

Binary frames are big-endian. The first two bytes are a packet count; each
packet then has a two-byte length. Packet types are inferred from the length:

| Length | Contents |
|---|---|
| 8 | LTP |
| 28 | Index quote (LTP, OHLC, change) |
| 32 | Index full (adds exchange timestamp) |
| 44 | Quote (LTP, LTQ, ATP, volume, buy/sell, OHLC) |
| 184 | Full (adds OI, exchange timestamp, 5×5 depth) |

Prices are integers in paise (`/100`), except currency derivatives
(`/10,000,000`) and BCD/NCO (`/10,000`). One-byte heartbeat frames are ignored.

## History

`requestHistory` is asynchronous and runs on a dedicated worker. Requests are
paced (default 350 ms, below Kite's 3 requests/second limit) and retried once on
failure. Ranges are split below Kite's published per-request caps, with a
one-day safety margin:

| Interval | Adapter chunk |
|---|---|
| `minute` | 59 days |
| `3minute`, `5minute`, `10minute` | 99 days |
| `15minute`, `30minute` | 199 days |
| `60minute` | 399 days |
| `day` | 1999 days |

The endpoint returns IST timestamps (`YYYY-MM-DDTHH:MM:SS+0530`), which are
converted to UTC epoch nanoseconds. `from`/`to` request parameters are formatted
as IST wall-clock strings. A host can pass `afterTime` for incremental
refreshes.

Only the intervals above are native. Other timeframes are re-bucketed locally
from the closest smaller native interval. Sub-minute requests are rejected
because Kite does not publish them.

## Instrument master and options

The per-exchange CSV is downloaded from `https://api.kite.trade/instruments/<EXCHANGE>`
and cached on disk through `BrokerInstrumentMasterCache` for 24 hours.
Exchanges: `NSE`, `NFO`, `BSE`, `BFO`, `MCX`, `CDS`, `BCD`.

The parser uses `instrument_token`, `tradingsymbol`, `name`, `expiry`, `strike`,
`lot_size`, `instrument_type`, `segment` and `exchange`. Index rows (blank
`instrument_type`, `segment=INDICES`) are kept as instruments. Option rows expose
`OptionInstrument` with expiry, strike, right and contract multiplier.

`requestOptionGreeks()` issues `GET /quote` snapshots and publishes
`OptionQuoteUpdate` values (LTP, OI, bid/ask). Kite Connect has **no option
Greeks endpoint**, so `capabilities().supportsGreeks` is false and Greek fields
are never invented. Requests are paced to one batch per 1.1 seconds.

## Rate limits and pacing

| Endpoint | Adapter pacing |
|---|---|
| Historical candles | 350 ms |
| `/quote` (REST fallback) | 1100 ms |
| `/quote` (option chain) | 1100 ms |

The defaults can be changed through `ZerodhaConfig` or the advanced credential
fields.

## Limitations

- Five depth levels (the standard full packet).
- No historical tick data.
- No option Greeks or implied volatility from the broker.
- No order/trade APIs.
- Access tokens expire daily at 06:00 IST; there is no refresh-token flow.
- The adapter owns a single WebSocket connection (Kite allows three per API
  key), so `maxLiveSubscriptions()` reports 3000.
