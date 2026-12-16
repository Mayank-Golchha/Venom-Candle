# Broker adapters

This component is built beside `VenomCandleChartingLib/`. It contains a
broker-neutral contract, shared networking/normalization infrastructure, and one
directory per broker. All chart-facing data uses the source-neutral `vc` types,
so the terminal and chart engine never learn a vendor wire format.

```
brokers/
  include/brokers/        BrokerAdapter, BrokerManager, capabilities, registry
  common/                 WebSocket/REST transport, pacing, depth, history, auth
  angelone/               Angel One SmartAPI implementation
  template/               copyable starter adapter
  BrokerRegistration.*    single compiled broker list
```

For the chart-facing structures, callbacks, option values, Greeks, and N-level
depth layout, see [API_REFERENCE.md](API_REFERENCE.md).

## Architecture

- `brokers/include/brokers/` is the reusable contract. It has no networking and
  no broker endpoints.
- `brokers/common/` owns generic transport and normalization only:
  `WebSocketClient` (TLS/plain WebSocket, reconnect/backoff, heartbeat,
  re-subscribe), `RestClient` (libcurl, timeouts, cancellation, bounded async
  queue), `RateLimiter`, `SubscriptionRegistry`, `DepthBook`, `HistoryChunker`,
  `JsonHelpers`, and TOTP helpers.
- Each broker directory owns its endpoints, authentication, request bodies,
  binary/JSON protocol decoder and capability declaration. Protocol decoding is
  never moved into `common/`.
- `BrokerAdapter` remains the single interface. Existing method names are
  unchanged; `capabilities()` is an optional virtual addition with a
  zero-capability default.

## Dynamic capabilities

Hosts should query `BrokerAdapter::capabilities()` (or
`BrokerManager::capabilities(id)`) instead of assuming every provider supplies
the same data:

```cpp
const auto caps = adapter.capabilities();
if (caps.supportsMarketDepth)
    useDepth(caps.maxBidDepth, caps.maxAskDepth); // maxima, not a fixed size
if (caps.supportsVariableDepth)
    acceptAnyLevelCountAtOrBelowTheMaximum();
if (caps.supportsHistoricalCandles)
    requestHistory(...);
```

`maxBidDepth`/`maxAskDepth` are maximum real levels. A provider may publish
fewer levels for an instrument or update. The framework never pads a book to a
fixed size and never invents quantities or order counts. `-1` in
`MarketDepthLevel::bidOrders`/`askOrders` means the provider did not supply a
count.

`BrokerManager::brokers()` now also returns each adapter's capabilities, and
`BrokerManager::Connection::capabilities()` forwards to the adapter.

## Compiled registration

Adding a compiled broker requires three things:

1. Add `brokers/<broker-id>/` with its own `CMakeLists.txt` and a target named
   `<broker-id>` (copy `template/`).
2. Add one factory line in `brokers/BrokerRegistration.cpp`:

   ```cpp
   registry.add("my-broker", [] {
       return std::unique_ptr<BrokerAdapter>(std::make_unique<MyBrokerAdapter>());
   });
   ```

3. Optionally use `VC_REGISTER_BROKER("my-broker", MyBrokerAdapter)` in the
   adapter translation unit instead of the central line when the host links the
   source directly.

The aggregate `brokers/CMakeLists.txt` adds `common` plus every broker folder
that has a `CMakeLists.txt`, builds `venom_broker_registry`, and exposes
`venom_brokers`. There is no DLL/plugin loader: registration is ordinary
compiled C++. The terminal calls `vc::brokers::registerBuiltInBrokers()` once and
resolves adapters through `BrokerRegistry`.

## Build and test

From a host that already defines `venomcandle_core`:

```cmake
add_subdirectory(brokers)
target_link_libraries(your_app PRIVATE venom_brokers)
```

A broker can also be built standalone:

```sh
cmake -S brokers/angelone -B build/angelone -G Ninja \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 \
      -DANGELONE_BUILD_TESTS=ON -DBROKER_COMMON_BUILD_TESTS=ON
cmake --build build/angelone
ctest --test-dir build/angelone --output-on-failure
```

Tests cover depth sizes 5/20/50, zero-size padding, missing order counts,
partial depth updates, JSON/binary normalization, subscription generations,
history chunking, invalid messages and capabilities. The adapter tests never
use the network.

## Connect an adapter

```cpp
vc::brokers::BrokerManager brokers;
MyBrokerAdapter myBroker;
brokers.add(myBroker);

if (auto* source = brokers.connection("my-broker"))
    chart.setMarket(instrument, *source);
```

Wire optional quote outputs to the chart's thread-safe update methods:

```cpp
vc::brokers::BrokerDataCallbacks updates;
updates.optionQuote = [&chart](const vc::OptionQuoteUpdate& quote) {
    chart.updateOptionQuote(quote);
};
updates.optionGreeks = [&chart](const vc::OptionGreeks& greeks) {
    chart.updateOptionGreeks(greeks);
};
updates.strikeLtp = [&chart](double strike, vc::TimestampNs time, double ltp) {
    chart.updateStrikeLtp(strike, time, ltp);
};
updates.strikeData = [&chart](double strike, vc::TimestampNs time, double ltp,
                              const auto& delta, const auto& gamma, const auto& theta,
                              const auto& vega, const auto& rho) {
    chart.updateStrikeData(strike, time, ltp, delta, gamma, theta, vega, rho);
};
updates.marketDepth = [&chart](std::span<const vc::MarketDepthLevel> levels) {
    chart.updateMarketDepth(levels);
};
source->setDataCallbacks(std::move(updates));
```

Clear the callbacks before the chart is destroyed with
`source->clearDataCallbacks()`. Live trades continue through the normal
generation-scoped `MarketDataSource` callback.

The manager keeps non-owning adapter pointers, so adapters must outlive their
registered connections and any charts using them. Stop or switch chart
subscriptions before removing a broker or destroying its adapter.

`requestHistory` must return promptly and deliver its callback asynchronously.
Pass subscription generations through unchanged and stop live callbacks after
`unsubscribe`. Override the `Instrument` overload when a broker requires its
stable instrument ID. Map broker trades to `vc::Tick` without retaining or
copying unbounded tick history.

The terminal calls `connectWithCredentials()` with the contents of that broker's
credentials file. To provide a live options chain, implement
`requestOptionInstruments()` asynchronously and return source-neutral option
contracts. Publish option quote updates with the configured underlying's
`Instrument::cacheKey()`. Implement `requestOptionGreeks()` when the provider
offers Greeks. A broker can also override `defaultChartInstrument()` to choose
the correct initial symbol without putting vendor naming rules in the terminal.

## Per-broker credentials

Every broker folder has its own `credentials.json`, because brokers require
different login fields. Copy `template/credentials.json` when starting a broker,
then document the fields in that broker's `README.md` and
`credentials.schema.json`. Keep real credentials local: `brokers/.gitignore`
excludes each broker's `credentials.json` while allowing the empty template file
to remain shareable. Do not put keys, secrets, passwords, PINs, or TOTP values in
source control or logs.

## Logos and assets

Put the broker logo at `brokers/<broker-id>/logo.svg` (or another supported
image format) and return that relative path from `logoPath()`.
