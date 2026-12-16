# Dhan broker adapter

DhanHQ **API v2** integration for Venom Candle. The adapter translates Dhan
REST responses and the Dhan binary market feed into the source-neutral `vc`
types, so chart code never sees a Dhan payload.

```
DhanAdapter        BrokerAdapter implementation (subscriptions, history,
                   options, REST fallback, credentials)
DhanRest           HTTP endpoints, request bodies, response decoding
DhanProtocol       pure binary feed decoder, segment/date helpers, CSV parser
DhanWebSocket      alias of the shared brokers/common WebSocketClient
```

Shared transport, pacing, depth normalization and TOTP generation come from
`brokers/common`; this folder contains only Dhan-specific knowledge.

## Data coverage

| Feature | Dhan source | Notes |
|---|---|---|
| Live ticks | Standard Dhan market feed (request code `21`) | LTP, LTQ, LTT, volume, OHLC and OI |
| Depth | Dedicated 20/200-level WebSocket | Dhan plan is auto-detected by trying 200 first and falling back on entitlement error `806`; can be set to `20` or `200` explicitly |
| Intraday history | `POST /charts/intraday` | Native `1`, `5`, `15`, `25`, `60` minute bars |
| Daily history | `POST /charts/historical` | Back to instrument inception |
| Other timeframes | local re-bucket | From the nearest native interval |
| Option contracts | public instrument master | `NSE_FNO`, `BSE_FNO`, `MCX_COMM`, ... |
| Option quotes / Greeks | `POST /optionchain` | LTP, OI, IV, bid/ask and Greeks |
| REST quote fallback | `POST /marketfeed/quote` | Up to 1000 instruments per request |
| Token generation | `POST /app/generateAccessToken` | Client ID + PIN + TOTP |
| Token renewal | `GET /RenewToken` | Existing access token |

Order placement, portfolio, funds and other trading APIs are intentionally out
of scope. This adapter is market-data only.

## Credentials

`credentials.json` is per-broker and git-ignored. Use
`credentials.example.json` as the template:

```json
{
  "client_id": "YOUR_DHAN_CLIENT_ID",
  "access_token": "YOUR_DAILY_ACCESS_TOKEN",
  "depth_level": "auto",
  "pin": "",
  "totp_secret": ""
}
```

Either supply a daily `access_token`, or leave it empty and provide `pin` plus
`totp_secret`. `connect()` mints a token with
`POST https://auth.dhan.co/app/generateAccessToken` when the token is missing.
`refreshAccessToken()` calls `GET /RenewToken`.

The host can also configure the adapter directly:

```cpp
vc::brokers::DhanConfig config;
config.credentials.clientId = "...";
config.credentials.accessToken = "...";
vc::brokers::DhanAdapter adapter(config);
if (!adapter.connect())
    std::cerr << adapter.lastCredentialError() << '\n';
```

Secrets are never logged and are wiped on shutdown. `GET /profile` is only
called when `validate_token_on_connect` is true.

## Build

The target is self-registering (`VC_REGISTER_BROKER`), so it is built as an
object library (`dhan_objects`) and exposed through the `dhan` interface target.
That keeps the registration constructor in the final executable instead of an
unreferenced static-archive member.

From the aggregate build:

```cmake
add_subdirectory(brokers)
target_link_libraries(your_app PRIVATE venom_brokers)
```

Standalone:

```sh
cmake -S brokers/dhan -B build/dhan -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 \
      -DDHAN_BUILD_TESTS=ON
cmake --build build/dhan
ctest --test-dir build/dhan --output-on-failure
```

Dependencies: C++20, libcurl, Boost.Beast/Asio, OpenSSL, Threads and the
vendored `nlohmann/json`.

## Live feed

The adapter owns one standard live-feed socket and one dedicated depth socket.
The standard feed allows 5000 instruments per connection. The depth socket
allows up to 50 instruments at 20 levels or one at 200 levels;
`maxLiveSubscriptions()` reports the active depth limit. The standard feed URL is:

```
wss://api-feed.dhan.co?version=2&token=<token>&clientId=<clientId>&authType=2
```

Subscriptions are JSON text frames. The adapter subscribes with the Full
packet for price, OHLC, and OI. Depth uses a second WebSocket so the account's
20/200-level book is not truncated by the standard feed's five levels.

```json
{"RequestCode":21,"InstrumentCount":1,
 "InstrumentList":[{"ExchangeSegment":"NSE_EQ","SecurityId":"2885"}]}
```

Unsubscription uses request code `22`. On reconnect the shared transport asks
the adapter for the current subscription list, so cancelled instruments are not
revived.

### Full market depth

The adapter uses `wss://depth-api-feed.dhan.co/twentydepth` for 20 levels and
`wss://full-depth-api.dhan.co/` for 200 levels. Both append the Dhan token,
client ID, and `authType=2`. The login field `depth_level` accepts `auto`,
`20`, or `200`. `auto` starts with 200 and switches to 20 when Dhan sends
disconnect code `806` (Data API entitlement required). The app's live
subscription limit follows the active mode: 1 instrument for 200 levels and
50 for 20 levels. Full depth is supported by Dhan for NSE_EQ and NSE_FNO;
other segments retain the standard five-level depth.

Binary frames are little-endian and may contain several packets; the decoder
walks each packet by its declared length. Supported packet codes: ticker (`2`),
quote (`4`), OI (`5`), previous close (`6`), market status (`7`), full (`8`),
legacy market depth (`3`) and feed disconnect (`50`).

## History

`requestHistory` is asynchronous and runs on a dedicated worker. Requests are
paced (default 1.1 s) and retried once on failure. Intraday data is requested in
89-day chunks; daily data in 3650-day chunks. A host can pass `afterTime` for
incremental refreshes.

Dhan's `toDate` is treated as non-inclusive, so the adapter adds one day to the
IST end date and filters candles locally to the requested range.

Only the following intraday intervals are native: `1`, `5`, `15`, `25`, `60`
minutes. Other timeframes are re-bucketed from the closest smaller native
interval. Sub-minute requests are rejected because Dhan does not publish them.

## Instrument master and options

The public segment-wise master is downloaded from
`https://api.dhan.co/v2/instrument/<SEGMENT>` and cached on disk through
`BrokerInstrumentMasterCache` for 24 hours. Segments: `IDX_I`, `NSE_EQ`,
`NSE_FNO`, `BSE_EQ`, `BSE_FNO`, `MCX_COMM`, `NSE_CURRENCY`, `BSE_CURRENCY`.

The detailed CSV parser uses `SECURITY_ID`, `INSTRUMENT`, `SYMBOL_NAME`,
`UNDERLYING_SYMBOL`, `SM_EXPIRY_DATE`, `STRIKE_PRICE`, `OPTION_TYPE` and
`LOT_SIZE`. Option rows expose `OptionInstrument` with expiry, strike, right and
contract multiplier.

`requestOptionGreeks()` calls `POST /optionchain` and publishes
`OptionQuoteUpdate` values (LTP, OI, OI change, IV, bid/ask and Greeks). Requests
are paced to one per three seconds per underlying/expiry.

## Rate limits and pacing

| Endpoint | Adapter pacing |
|---|---|
| History | 1100 ms |
| `/marketfeed/quote` | 1100 ms |
| `/optionchain` | 3100 ms |
| `/optionchain/expirylist` | 3100 ms |

The defaults can be changed through `DhanConfig` or the advanced credential
fields.

## Limitations

- Dhan full depth is limited to NSE cash and NSE F&O. Other segments expose the
  standard five levels.
- No historical tick data.
- No order/trade APIs.
- Option-chain Greeks are snapshots, not a continuous stream.
