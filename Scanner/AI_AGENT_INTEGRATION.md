# AI Agent Integration Guide

This project is a C++20 scanner library. It provides data structures and
calculations; the host application owns broker connections, credentials,
network requests, retries, refresh schedules, and reconnection. Do not add a
real broker integration here. Read [SCANNER_API.md](SCANNER_API.md) and include
`<venom/scanner/venom_scanner.h>` in the host application.

## Keep the two capacity budgets separate

WebSocket capacity is a count of simultaneously subscribed symbols. Configure
it from the selected broker's current limit and reserve the slots the host
needs for other WebSocket consumers. The scanner receives the remaining slots:

```cpp
// Example only: host has 100 WebSocket symbol slots and reserves 50.
vc::scanner::SubscriptionCapacity wsCapacity{
    .maxActiveSymbols = 100,
    .reservedSymbols = 50,
};
auto wsSelection = vc::scanner::DynamicSubscriptionManager::select(
    prioritizedUniverse.ids(), wsCapacity);
// Subscribe wsSelection.symbols. Keep prioritizedUniverse intact.
```

Provide candidates in priority order (strongest first). Recompute the desired
selection as priorities change; the host adapter decides when to rotate without
causing unnecessary unsubscribe/subscribe churn. For a different broker or
account, pass different numbers. Never hardcode a vendor name or limit in the
scanner library.

REST has a separate budget measured in requests, concurrent requests, and
endpoint quotas. WebSocket symbol slots do not pay for or limit REST calls.
Likewise, REST capacity does not increase the number of live WebSocket symbols.
Use `BrokerRequestScheduler` with the host's configured REST quotas:

```cpp
using namespace vc::scanner;
BrokerRequestScheduler rest({.perSecond = 5, .perMinute = 100,
                             .maxConcurrent = 2});
rest.setEndpointQuota("option-chain", {.perSecond = 2, .perMinute = 50,
                                        .maxConcurrent = 1});
```

Those values are examples only. A zero field means no limit for that specific
dimension. An all-zero global quota rejects requests. Before each REST call,
call `tryAcquire(endpoint, nowNs)`; if it returns false, defer the call. After
every acquired request completes or fails, call `release(endpoint)`. Enforce
the scheduler around actual requests, not around symbols or strikes.

## Fetch GEX efficiently across the full universe

Keep the full universe for analysis; do not reduce it to the WebSocket
selection. Create one option-chain request plan per option-enabled underlying.
The default plan covers five strikes on either side of ATM and represents one
range request, rather than eleven separate strike requests:

```cpp
auto plans = planGexRequests(fullUniverse, market, strikeStep, 5, priorities);
for (const auto& plan : plans) {
    if (!rest.tryAcquire("option-chain", nowNs())) continue;
    try {
        // Host adapter fetches plan.minStrike..plan.maxStrike in one request,
        // validates/timestamps the response, then releases the quota.
        fetchOptionChain(plan);
    } catch (...) {
        rest.release("option-chain");
        throw;
    }
    rest.release("option-chain");
}
```

In production, use a scope guard so `release` runs for every acquired request,
and put deferred plans into a paced queue. Prioritize developing orderflow,
nearby levels, stale GEX, then the rest of the universe. Coalesce duplicate
refreshes for an underlying. The library does not make network calls or apply
broker-specific retry policies.

After responses are validated and loaded into `OptionsData`, calculate the
strongest positive and negative GEX strike levels per symbol:

```cpp
auto levels = gexLevels(fullUniverse, /*topN=*/3, options, market,
                         GexConfig{.contractMultiplier = 1.0,
                                   .exposureScale = 0.01});
```

The convention is positive calls and negative puts, aggregated by strike.
Supply the appropriate contract multiplier for the feed and document its units
in the host application. These signs describe the configured calculation, not
verified dealer positions or guaranteed support/resistance.

For the combined GEX absorption scanner, refresh its cached levels only after
the host refreshes option-chain data. Then run `scan` on orderflow updates so
the scanner does not rerank GEX strikes for every trade:

```cpp
custom_scanners::GexAbsorptionScanner scanner;
scanner.refreshGex(fullUniverse, market, options, nowNs()); // after REST updates
auto current = scanner.scan(fullUniverse, market, orderflow); // on trade/update
```

It keeps the top positive and top negative GEX level per symbol. At positive
GEX, buyer absorption requires unusually heavy aggressive selling with price
failing to make meaningful downside progress. At negative GEX, seller
absorption requires unusually heavy aggressive buying with price failing to
make meaningful upside progress. “Unusually heavy” compares the current
lookback volume with the preceding equal-sized trade window; until that
baseline exists, no absorption signal is emitted. Aggressive buying while
price is falling cannot count as buyer absorption. The host chooses REST
refresh intervals.

## WebSocket trades, orderflow, and absorption

Send only executed trades to `OrderflowAnalyticsEngine`; do not treat quote or
LTP-only updates as trades. Pass the latest quote so the library can classify
an unknown aggressor side using bid/ask, then tick rule. Unknown trades remain
unknown when evidence is insufficient.

```cpp
OrderflowAnalyticsEngine orderflow(512); // bounded per-symbol trade history
orderflow.ingest(market, instrumentId, executedTrade, latestQuote);
auto flow = orderflow.latest(instrumentId, 64);

auto vwap = vwapLevels(fullUniverse, market);
auto levelsForAbsorption = marketLevels(levels, vwap);
AbsorptionDetectionEngine absorption;
auto active = absorption.isAbsorption(fullUniverse, market, orderflow,
                                      levelsForAbsorption);
```

`active` contains the symbols currently meeting the configured minimum
execution/volume, relative-volume, low-displacement, and level-proximity checks. Tune
`AbsorptionConfig` for the instrument and feed. This detector is an initial
screen, not a fully confirmed signal state machine. The host should expose data
quality and stale option-chain state alongside results and should not fabricate
missing trades, Greeks, or levels.

## Operational flow

1. Load the instrument master and define the full `Universe`.
2. Rank symbols with host-side lightweight data; select WebSocket symbols using
   `SubscriptionCapacity`.
3. Subscribe through the host adapter; feed quote snapshots and executed trades
   to the market/orderflow layer.
4. Plan REST option-chain ranges across the full universe, pace them with
   `BrokerRequestScheduler`, and refresh/cache the validated data.
5. Recalculate GEX levels when chain data changes; combine them with current
   VWAP levels and query absorption on trade/orderflow updates.
6. Rotate WebSocket symbols only when the desired set changes enough to justify
   the churn. Keep REST refresh scheduling independent of that rotation.
