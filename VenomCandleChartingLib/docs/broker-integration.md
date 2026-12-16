# Broker integration notes

Use this as the host-side checklist when connecting a broker. The library does not handle broker login, sockets, symbol lookup, reconnects, or exchange-specific message parsing. Convert broker messages to the source-neutral types below and keep the adapter alive while charts use it.

## Chart candles and trades

Implement `vc::MarketDataSource` when the chart should request history and subscribe to live trades. `requestHistory()` must return quickly and call its callback asynchronously. Pass the returned generation through unchanged. Implement `unsubscribe(generation)` and stop callbacks for that subscription when requested. Prefer the `Instrument` subscription overload when the broker needs its instrument ID.

Start or switch the chart with `chart.setMarket(instrument, broker)`. This requests history and starts the generation-scoped live subscription.

Map trades to `vc::Tick {timestampNs, price, quantity, side, sequence}` and deliver them through the supplied live callback. If trades should also be persisted and aggregated by `MarketDataEngine`, use `vc::BrokerTickFeed`: call `onHistoricalTicks(span)` for history batches and `onLiveTick()` or `onLiveTicks()` for streaming updates.

## Instrument setup

Register the host's instruments on the chart (or through `Application::addInstruments`). Set `supportsOptions` for F&O instruments and `isIndex` for index choices shown in the Options Chain tool. Preserve the broker ID in `Instrument::id`; `cacheKey()` is used to distinguish underlyings in option data.

## Option quotes

Call `Chart::updateOptionQuote(const vc::OptionQuoteUpdate&)` for each contract update. The key is underlying cache key + expiry + strike + call/put. Expiry is Unix epoch nanoseconds. Fields are optional: provided finite values replace prior values, while omitted fields are kept. The API is safe from broker callback threads.

For the simple strike-only LTP path, `updateStrikeLtp(strike, timestampNs, ltp)` avoids Greeks processing. `updateStrikeData(...)` updates LTP and merges the optional Greeks. These strike-only methods are suitable when a chart holds one option contract set; use `updateOptionQuote` for a full chain with both rights and multiple expiries.

## Multi-depth book

Call `Chart::updateMarketDepth(span)` with the complete current `MarketDepthLevel` snapshot. Each row is `{price, bidSize, askSize}`; bid and ask can be zero when that side has no size at that price. This replaces the previous snapshot. The Limit Order overlay plots bid minus ask size by price, so send the full book on each broker depth refresh. Invalid prices are dropped and invalid/negative sizes become zero.

## Example callback mapping

```cpp
vc::OptionQuoteUpdate update;
update.contract = {instrument.cacheKey(), expiryNs, strike, vc::OptionRight::Call};
update.timestamp = exchangeTimestampNs;
update.ltp = brokerLtp;
update.openInterest = brokerOi;
update.oiChange = brokerOiChange;
update.delta = brokerDelta; // leave unset if unavailable
chart.updateOptionQuote(update);

std::vector<vc::MarketDepthLevel> book = convertBrokerBook(message);
chart.updateMarketDepth(book);
```

The host must stop broker callbacks before destroying their target `Chart` or feed objects. For normal chart history/live subscriptions, use the `MarketDataSource` generation and unsubscribe lifecycle rather than retaining callbacks past chart shutdown.
