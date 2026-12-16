# Market data engine

`MarketDataEngine` is an optional source-facing layer over the existing `Chart::submitTick` API. It stores individual trades in append-only block files, aggregates every accepted tick into registered NSE-session candle periods, and keeps reusable buy/sell price-level totals.

```cpp
vc::MarketDataEngine market("data/reliance.vticks", 0.05);
chart.attachMarketDataEngine(&market);
chart.setAggregationTimeframe(vc::AggregationTimeframe::intraday(300));

// Existing feeds keep using the familiar chart API.
chart.submitTick({timestampNs, price, quantity, vc::TradeSide::Buy, sequence});
chart.processPendingData();
```

`Chart::setAggregationTimeframe` switches among registered periods without replaying ticks. Standard 1m, 3m, 5m, 15m, 30m, 1h, 4h, daily, weekly, and monthly periods are registered by default. Register a custom period with `market.registerTimeframe(AggregationTimeframe::intraday(seconds, session))` before using it. Custom periods registered after ingestion start with future ticks only.

`MarketDataEngine::ingest` also supports sources that submit directly. It places ticks on the preallocated bounded writer queue and updates the in-memory candle and price-level indexes. Disk blocks are encoded with timestamp/price deltas and varints, with a checksum and timestamp index per block. A partial trailing block is truncated on reopen. Sequence gaps and duplicate/non-increasing sequence values are reported by `storageDiagnostics()`; trades are preserved rather than deduplicated.

### Options chain tool

Mark optionable underlyings in the instrument master supplied by the host. Only optionable instruments expose **Options Chain** in the Tools menu; index choices are those marked as both an index and optionable:

```cpp
chart.addInstruments({
    {"NIFTY_ID", "Nifty 50", "NIFTY", "NSE", true, true},
    {"RELIANCE_ID", "Reliance Industries", "RELIANCE", "NSE", true, false},
    {"INFY_ID", "Infosys Limited", "INFY", "NSE", false, false},
});
```

Publish call and put contracts independently. `underlying` uses the selected instrument's `cacheKey()`, and `expiry` uses nanoseconds since the Unix epoch. Every field is optional, so providers can send LTP, OI, OI change, IV, or any subset of Greeks; omitted fields preserve their last value. Updates are keyed by underlying, expiry, strike, and call/put side:

```cpp
vc::OptionQuoteUpdate update;
update.contract = {instrument.cacheKey(), expiryTimestampNs, 25650.0, vc::OptionRight::Call};
update.timestamp = exchangeTimestampNs;
update.ltp = 356.55;
update.openInterest = 6018;
update.oiChange = -1512;
update.impliedVolatility = 14.81;
update.delta = 0.74;
chart.updateOptionQuote(update);
```

The Options Chain window selects from the index instruments and expiries with available data, and refreshes the table from the selected contract set. It displays call/put LTP, OI, OI change, IV, and Greeks around the strike column. `optionChainSnapshot(underlyingKey, expiry)` is available to hosts that need the same data outside the built-in UI.

When the app uses its built-in demo market source, a `DemoOptionChainBroker` runs in the frame loop and publishes synthetic option quotes every 200 ms. **Tools → Options Chain** shows the chain over the selected chart; use its row's **+** button to open an independent floating window. Supplying a real market data source disables the test broker; production adapters can publish through `Chart::updateOptionQuote()` from their own callbacks.

Broker integrations can use `BrokerTickFeed` as the callback target for both backfill and streaming events. Map each broker trade into the library's `Tick` (`timestampNs`, `price`, `quantity`, `TradeSide`, and optional sequence), then call `onHistoricalTicks(span)` for each historical response batch and `onLiveTick(tick)` or `onLiveTicks(span)` from the live subscription callback. Accepted events follow the same persistence and aggregation path and become available to charts, indicators, and analytics. The adapter is transport-agnostic; the application implements broker authentication, requests, reconnects, and callback registration. The feed reports accepted/rejected counts through `stats()`. If a broker streams live updates while backfill is loading, pass both through the feed; ordering and overlap behavior depends on the broker's event timestamps/sequences, and duplicate trades are retained and diagnosed rather than silently removed.

### Option strike quotes

Broker adapters can publish option-chain quotes directly to a `Chart`. For a high-rate LTP feed, use `updateStrikeLtp`; it updates the strike's in-memory row without touching Greeks:

```cpp
chart.updateStrikeLtp(22500.0, exchangeTimestampNs, 123.45);
```

When the broker also supplies Greeks, use `updateStrikeData`. Greek arguments are optional and ordered delta, gamma, theta, vega, rho. Missing or non-finite Greeks keep their last known values:

```cpp
chart.updateStrikeData(22500.0, exchangeTimestampNs, 123.45,
                       0.42, 0.0012); // delta and gamma only
```

Read one strike with `strikeData(strikePrice)`, or get a copied list with `strikeDataSnapshot()`. Updates and reads are safe across broker callback threads. Strike price is the key, so keep different underlyings or expirations in separate charts when they have identical strikes. `clearStrikeData()` clears the current option-chain data.

The default queue is bounded to 1,000,000 events, each default timeframe retains at most 1,000,000 candles, the raw block cache defaults to 64 MiB, and price-level summaries default to a 128 MiB budget. Tune these limits in the engine constructor for the target deployment.

`requestVisibleRange` schedules visible blocks first, then prefetches both margins with the current scroll direction prioritized. `Chart` automatically tracks its visible time range when an engine is attached. Rendering code should use `tryReadCachedRange` or `tryQueryCachedPriceLevels`, which never read the file and may return partial cached ticks while the prefetcher fills the rest. `queryPriceLevels` can read edge blocks from disk and belongs on a worker thread.

Indicators and tools can read timeframe candles with `visitCandles` to avoid copying while keeping a concurrent producer safe, or use `candles` when a copied snapshot is appropriate. `PriceLevelAggregate` exposes per-price buy, sell, unknown, total, and delta volumes. The built-in Fixed Range Volume Profile uses cached tick-level aggregates when available and retains its OHLC estimate as a fallback for candle-only charts or uncached edge blocks.

`TradingSession` defaults to NSE local time (UTC+05:30), a 09:15–15:30 session, and weekdays. Supply exchange holidays through `holidayDays`; each value is the `std::chrono::sys_days` day count from 1970-01-01. Intraday periods align to the session open; daily, ISO-weekly, and calendar-monthly periods use local exchange boundaries.

### Limit Order depth input

Publish the broker's current multi-level order-book snapshot with `Chart::updateMarketDepth`. Each row has a price and bid/ask size at that price. The function replaces the previous snapshot, so pass the complete depth set for each refresh. It is safe to call from the broker's callback thread:

```cpp
const vc::MarketDepthLevel depth[] = {
    {25650.0, 820.0, 0.0},
    {25650.5, 0.0, 640.0},
    {25649.5, 510.0, 0.0},
};
chart.updateMarketDepth(depth);
```

Add the registered **Limit Order** overlay from the indicator menu, or create it in code with `chart.addOverlay<vc::LimitOrder>()`. It bins the visible depth by price and plots bid excess in the positive color and ask excess in the negative color. Its width, price resolution, left snap, and colors use the same settings as Delta Profile. `chart.marketDepth()` returns the current immutable snapshot view.

The raw tick file is append-only and bounded in RAM, but the current price-level summary index is an in-memory, byte-capped cache. On restart, candle and price-level indexes are rebuilt only from newly ingested ticks; historical file replay/reindexing is not yet automatic. The built-in application does not connect to any broker by default; use `BrokerTickFeed` from the host application or implement a broker-specific connector that calls its callbacks. The host owns engine/feed lifetime and attaches the engine to a chart. The chart remains responsible for rendering and indicators continue to consume its active `CandleSeries`.

Run `venomcandle_market_data_bench [events]` for submission throughput, flush latency, indexed read throughput, compressed bytes per tick, prefetch latency/cache hit rate, working-set size, and queue loss on the current machine. These figures are local measurements, not guarantees for other storage devices or feed patterns.

## Switching a chart's market

Use `Chart::setMarket` to change the symbol without replacing the `Chart` object. Indicators, their settings, panes, drawings, viewport, and renderer resources stay attached. `MarketDataSource` is the small adapter interface your broker client implements:

Call `setMarket` on the thread that owns chart/frame updates. Provider history and live callbacks are safe from provider-owned worker threads.

```cpp
chart.addInstruments({
    {"NSE_EQ|RELIANCE", "Reliance Industries", "RELIANCE", "NSE"},
    {"NSE_EQ|INFY", "Infosys Limited", "INFY", "NSE"},
});

class BrokerAdapter : public vc::MarketDataSource {
public:
    void requestHistory(const vc::MarketHistoryRequest&, HistoryCallback) override;
    void subscribeLive(const std::string&, std::uint64_t generation, LiveCallback) override;
    void unsubscribe(std::uint64_t generation) noexcept override;
};

broker.start(); // Keep the adapter alive while the chart uses it.
chart.setMarketDataSource(&broker); // optional: lets the built-in search bar switch markets
chart.setMarket(chart.instruments().all().front(), broker);
```

The built-in search bar matches the configured instruments by symbol, company name, or exchange. Selection passes the full `Instrument` (including the broker instrument ID) through `setMarket` without replacing the chart. Providers that need the ID for live subscriptions can override `subscribeLive(const Instrument&, ...)`; the symbol-only overload remains supported for existing providers. Add the same instrument list through `Application::addInstruments` when using the demo application.

`requestHistory` must return promptly and invoke its callback asynchronously with chronological candles and/or ticks. For an uncached symbol, `afterTime` is empty and the provider returns the requested history. On a cache hit, the chart shows that snapshot while requesting updates from the cached boundary (inclusive, allowing the latest candle to be corrected). Live events arriving during history loading are buffered and applied after the replacement snapshot. Old subscriptions are stopped automatically. Responses and ticks carry a generation internally, so late callbacks from a previous symbol are ignored.

When a history request throws or reports `success == false`, the chart retries
up to three times after 500 ms, 1 s, and 2 s. This retry policy is in the
source-independent chart layer, so broker-backed and built-in data sources use
the same behavior. A successful empty response is not retried.

History is prepared on a chart-owned worker. `processPendingData()` moves the prepared candle series into the existing chart at the frame boundary; it does not rebuild indicators or GPU objects there. The next indicator update recalculates symbol-dependent values, and the candle renderer sees a monotonically advanced series revision so it refreshes the existing GPU instance buffers. Configure separate LRU limits with `chart.setMarketCacheLimits({candleBytes, tickBytes})`; instrument-aware cache keys include exchange, symbol, and broker ID. The UI displays loading and provider error status while a selection resolves.

Because an attached `MarketDataEngine` has one instrument's indexes and file path, `setMarket` detaches it to prevent new-symbol ticks from leaking into the previous instrument's store. A host that needs persistent tick analytics should own one engine per instrument and connect its broker feed to the appropriate engine.

The chart keeps a non-owning reference to the source. The source must outlive the chart's active subscription; destroying the chart calls `unsubscribe` for its current generation. Feed implementations should make `unsubscribe` safe during shutdown, and history callbacks should report an empty snapshot only when the symbol truly has no history.
