# Venom Candle Terminal

The terminal is a host application kept separate from `VenomCandleChartingLib`
and the broker adapters. Its startup and options-chain code uses the common
`BrokerAdapter` interface. Broker-specific login and instrument-master details
stay inside a small provider registration and the broker adapter.

## Build

From the workspace root in an MSYS2 UCRT64 environment:

```sh
cmake -S terminal -B build/terminal -G Ninja \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 \
      -DVENOMCANDLE_BUILD_ENGINE_API=ON
cmake --build build/terminal --target VenomTerminal VenomCandleServer
```

This enables the optional Engine API and builds the broker-free chart host next
to the server. Run `build/terminal/bin/VenomCandleServer.exe` from the same
environment so the SDL, Vulkan, curl, and compiler runtime libraries are
available. The first `chart.create` request launches the standalone chart
window; include `bars` in the request to use supplied OHLCV data without a
broker login. `VenomTerminal.exe` remains available for broker-connected use.

The normal broker terminal does not connect to the Engine API host bridge by
default, so API traffic cannot affect broker or Replay Mode charts. To build
`VenomTerminal.exe` as an API-controlled desktop host, configure with
`-DVENOMTERMINAL_ENABLE_ENGINE_HOST_BRIDGE=ON`. This is separate from
`VENOMCANDLE_BUILD_ENGINE_API`, which builds the server and standalone chart
host.

## Broker folders

The picker scans direct children of `brokers/`. A broker appears when its
folder contains a PNG logo and `credentials.json`; the `template` folder is
excluded. The form reads `credentials.schema.json`, while display metadata
comes from `broker.json`. Adding a broker requires implementing the common
authentication, async option-instrument catalog, and optional Greeks hooks,
then registering its adapter in `BrokerFactory.cpp`.

Keep actual credentials local. `brokers/.gitignore` excludes broker
`credentials.json` files from source control.

The options-chain symbols are configured in `config/options_symbols.json`.
The chart launches before the broker asynchronously loads its option
instrument catalog. The terminal subscribes to up to 124 contracts near the
center strike for each configured underlying's nearest expiry. Each adapter
maps broker quotes to the configured underlying's `Instrument::cacheKey()` and
can publish normalized `OptionFlowTrade` events through `BrokerDataCallbacks`.
Options Flow consumes that broker-neutral event, so provider-specific quantity,
lot-size, timestamp, and quote-depth handling stays inside the adapter.

## Replay Mode

Replay Mode is a file-backed `BrokerAdapter`; it does not contact a broker. Pick
a CSV with the columns `time,ltp,top_bid,top_ask,ask_vol,bid_vol,trade_qty,recv_ts`.
The chart uses `recv_ts` (Unix seconds) as the tick timestamp, maps LTP, trade
quantity and top-of-book prices/sizes onto the shared tick type, and begins
paused. The floating Replay Controls window provides Play/Pause and playback
speed. The file rows are streamed through the regular chart market-data source.

## Layout

```text
terminal/
  src/
    BrokerCatalog.*  broker discovery, credential JSON, logo loading
    BrokerFactory.*  adapter registration
    LoginScreen.*    broker picker and credential form
    OptionChainConnector.*  async option catalog and live quote wiring
    Theme.*          terminal UI palette and drawing helpers
    main.cpp         adapter lifetime, login, and chart startup
```
