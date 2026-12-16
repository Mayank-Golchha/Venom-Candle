# Broker integration API reference

This page is a self-contained guide to the charting data structures used by
broker adapters. An adapter translates vendor messages into these `vc` types;
the host connects adapter callbacks to the corresponding `Chart` update methods.
Times are nanoseconds since the Unix epoch in UTC unless stated otherwise.

Authentication is broker-specific and is not part of the chart data API. Each
broker component folder must define its own `credentials.json` fields and
loading step; never share real credential values in source control or logs.

## Market data source

```cpp
namespace vc {
struct MarketHistory {
    std::vector<Candle> candles;
    std::vector<Tick> ticks;
    bool success = true;
};

struct MarketHistoryRequest {
    std::string symbol;
    Instrument instrument;
    Timeframe timeframe;
    std::uint64_t generation = 0;
    std::optional<TimestampNs> afterTime;
};

class MarketDataSource {
public:
    using HistoryCallback = std::function<void(std::uint64_t, MarketHistory)>;
    using LiveCallback = std::function<void(std::uint64_t, Tick)>;
    virtual ~MarketDataSource() = default;
    virtual void requestHistory(const MarketHistoryRequest&, HistoryCallback) = 0;
    virtual void subscribeLive(const std::string& symbol,
                               std::uint64_t generation,
                               LiveCallback) = 0;
    virtual void subscribeLive(const Instrument&, std::uint64_t generation,
                               LiveCallback); // default calls symbol overload
    virtual void unsubscribe(std::uint64_t generation) noexcept = 0;
};
}
```

`requestHistory` must return promptly and invoke its callback asynchronously.
Pass the request generation back unchanged. `afterTime` is empty for full
history; otherwise it is an inclusive boundary for incremental history. Live
callbacks may run on broker-owned threads. `unsubscribe(generation)` must stop
future live callbacks for that subscription. Override the `Instrument`
subscription overload when the provider needs its exchange or stable ID.

`MarketHistory::candles` contains OHLCV bars. `MarketHistory::ticks` can carry
historical trades when the host needs tick-level data. Set `success` to false
when the history request fails.

### Historical request range limits

Before calling a provider's history endpoint, split long ranges below its
published per-request maximum. Leave a documented safety margin when the
provider has inclusive endpoints, coarse timestamp precision, or boundary
semantics that can turn an exact-limit range into an over-limit request. Apply
the same safe cap to default/full-history windows and every chunk; clamp any
user-configured window to that cap. Keep the published limit and adapter's
safety margin explicit in the broker guide.

### Broker live-subscription budgets

Every adapter must enforce provider live-subscription limits at the adapter
boundary, even when the host also budgets optional feeds. Expose the provider's
maximum distinct live instruments and currently available slots through
`BrokerAdapter::maxLiveSubscriptions()` and
`BrokerAdapter::availableLiveSubscriptionSlots()`. Count unique provider tokens
(including the chart's primary symbol and spot feeds), not subscription
generations; subscribing to an already-active token must not consume another
slot. Reject or defer new unique tokens once the provider limit is reached, and
ensure reconnect payloads contain no more than the active capped set. Hosts
should reserve capacity for the primary chart/spot feeds before adding optional
option-chain or analytics subscriptions. Keep the limit configurable when the
provider's plan/session rules can vary, and document the source and scope of
the limit in the broker's own guide.

### Broker capabilities and registration

Adapters declare optional data support instead of forcing hosts to guess:

```cpp
struct BrokerCapabilities {
    std::size_t maxBidDepth = 0; // maximum real levels per side; 0 = no depth
    std::size_t maxAskDepth = 0;
    bool supportsLiveTicks = false;
    bool supportsMarketDepth = false;
    bool supportsVariableDepth = false; // fewer than max is valid; never padded
    bool supportsHistoricalTicks = false;
    bool supportsHistoricalCandles = false;
    bool supportsOptionsChain = false;
    bool supportsGreeks = false;
    bool supportsOrderUpdates = false;
    bool supportsRestQuotes = false;
    bool supportsInstrumentSearch = false;
    bool supportsOptionFlowTrades = false;
    bool supportsReconnect = false;
    bool supportsBinaryProtocol = false;
    bool supportsJsonProtocol = false;

    [[nodiscard]] constexpr bool hasDepth() const noexcept;
    [[nodiscard]] constexpr std::size_t maxDepthLevels() const noexcept;
};

[[nodiscard]] virtual BrokerCapabilities capabilities() const noexcept;
```

Query it through `BrokerAdapter::capabilities()`,
`BrokerManager::Connection::capabilities()`, or
`BrokerManager::capabilities(id)` (which returns `std::nullopt` for an unknown
id). `maxBidDepth`/`maxAskDepth` are maxima, not a fixed universal size.

Compiled brokers are resolved through `vc::brokers::BrokerRegistry`:

```cpp
vc::brokers::registerBuiltInBrokers();
auto adapter = vc::brokers::BrokerRegistry::instance().create("angelone");
bool available = vc::brokers::BrokerRegistry::instance().available("angelone");
```

`VC_REGISTER_BROKER(id, Type)` can self-register an adapter translation unit.
Adding a broker means adding its directory/CMake target and one factory line in
`BrokerRegistration.cpp`; there is no DLL/plugin system.

### Shared broker infrastructure

`brokers/common/` provides broker-neutral helpers. They contain no vendor
endpoints or message layouts:

- `WebSocketClient`: TLS/plain WebSocket, reconnect with backoff/jitter,
  heartbeat, headers, frame-size limit, re-subscribe payloads after reconnect.
- `RestClient`: libcurl GET/POST/PUT/DELETE/PATCH, TLS verification, timeouts,
  response headers, cancellation and a bounded async queue.
- `RateLimiter`: thread-safe request pacing for provider limits.
- `SubscriptionRegistry<T>`: generation-scoped subscription storage.
- `DepthBook`: variable-depth snapshots and index-stable partial updates.
- `HistoryChunker`, `sortAndDedupeCandles`, `rebucketCandles`,
  `filterCandlesFrom`: history range planning and candle normalization.
- `JsonHelpers`: optional number/integer/string/bool extraction.
- `generateTotp`, `wipeSecret`: RFC 6238 TOTP and secret cleanup.

Provider decoders remain in each broker directory and publish the `vc` types
below.

## Shared input types

```cpp
using TimestampNs = std::int64_t; // Unix epoch nanoseconds, UTC

enum class TradeSide : std::uint8_t { Unknown = 0, Buy = 1, Sell = 2 };
struct Tick {
    TimestampNs timestamp = 0;
    double price = 0.0;
    double quantity = 0.0;
    TradeSide side = TradeSide::Unknown;
    std::uint64_t sequence = 0; // optional exchange sequence
};

struct Candle {
    TimestampNs openTime = 0;
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    double volume = 0.0;

    [[nodiscard]] bool bullish() const noexcept { return close >= open; }
    void merge(const Candle& later) noexcept {
        high = std::max(high, later.high);
        low = std::min(low, later.low);
        close = later.close;
        volume += later.volume;
    }
};

struct Instrument {
    std::string id;       // broker's stable instrument key / token
    std::string name;
    std::string symbol;
    std::string exchange;
    bool supportsOptions = false;
    bool isIndex = false;
    [[nodiscard]] std::string cacheKey() const {
        if (exchange.empty() && id.empty()) return symbol;
        return id.empty() ? exchange + ":" + symbol : exchange + ":" + symbol + ":" + id;
    }
};

class Timeframe {
public:
    constexpr Timeframe() = default; // default is 60 seconds
    explicit constexpr Timeframe(std::int64_t seconds)
        : m_seconds(seconds > 0 ? seconds : 60) {}
    static constexpr Timeframe fromSeconds(std::int64_t seconds) { return Timeframe(seconds); }
    static constexpr Timeframe seconds(std::int64_t value) { return Timeframe(value); }
    static constexpr Timeframe minutes(std::int64_t value) { return Timeframe(value * 60); }
    static constexpr Timeframe hours(std::int64_t value) { return Timeframe(value * 3'600); }
    static constexpr Timeframe days(std::int64_t value) { return Timeframe(value * 86'400); }
    static std::optional<Timeframe> parse(std::string_view text);
    [[nodiscard]] std::string toString() const;
    [[nodiscard]] constexpr std::int64_t secondsCount() const noexcept { return m_seconds; }
    [[nodiscard]] constexpr std::int64_t nanoseconds() const noexcept {
        return m_seconds * 1'000'000'000LL;
    }
    [[nodiscard]] constexpr bool valid() const noexcept { return m_seconds > 0; }
    [[nodiscard]] TimestampNs bucketStart(TimestampNs timestamp) const noexcept;
    [[nodiscard]] constexpr bool operator==(const Timeframe&) const noexcept = default;

private:
    std::int64_t m_seconds = 60;
};

class InstrumentCatalog {
public:
    void add(Instrument instrument);
    void add(std::vector<Instrument> instruments);
    [[nodiscard]] const std::vector<Instrument>& all() const noexcept;
    [[nodiscard]] std::vector<const Instrument*> search(
        std::string_view query, std::size_t limit = 20) const;
};
```

`Instrument::id` should preserve the broker's instrument token. `cacheKey()`
distinguishes underlyings in option data; use it in `OptionContractKey::underlying`.
Its value is `symbol` when both exchange and ID are empty, otherwise
`exchange:symbol` when ID is empty, or `exchange:symbol:id` when ID is present.
`InstrumentCatalog` replaces entries by case-insensitive (exchange, symbol)
and supports a case-insensitive search over symbol, name, and exchange.

`Timeframe` stores a positive duration in seconds. A non-positive constructor
value becomes 60 seconds. `parse()` accepts strings such as `15s`, `5m`, `4h`,
`1d`, and `1w`; `bucketStart()` maps a timestamp to the start of its candle
bucket. `Candle::merge(later)` keeps this candle's open/openTime, updates high
and low to the extremes, uses the later candle's close, and adds volume.

## Option chain quotes

```cpp
enum class OptionRight : std::uint8_t { Call, Put };

struct OptionContractKey {
    std::string underlying; // usually Instrument::cacheKey()
    TimestampNs expiry = 0;
    double strikePrice = 0.0;
    OptionRight right = OptionRight::Call;
};

struct OptionQuoteUpdate {
    OptionContractKey contract;
    TimestampNs timestamp = 0;
    std::optional<double> ltp, openInterest, oiChange, impliedVolatility;
    std::optional<double> delta, gamma, theta, vega, rho;
};

struct OptionContractQuote {
    OptionContractKey contract;
    TimestampNs timestamp = 0;
    std::optional<double> ltp, openInterest, oiChange, impliedVolatility;
    std::optional<double> delta, gamma, theta, vega, rho;
};
```

Expiry is Unix epoch nanoseconds. A quote update is a patch: set only fields
provided by the broker. Finite provided values replace stored values; absent or
non-finite fields leave previous values unchanged. Older timestamps do not
overwrite a newer contract quote.

Send full contracts through `Chart::updateOptionQuote(update)`. Read stored
contracts with `Chart::optionChainSnapshot(underlying, expiry)`; expiry `0`
means all expiries. Read expiry values with `Chart::optionExpiries(underlying)`.

## Timestamped Greeks and strike quotes

```cpp
struct OptionGreeks {
    TimestampNs timestamp = 0;
    std::optional<double> delta, gamma, theta, vega, rho;
};

struct StrikePriceQuote {
    double strikePrice = 0.0;
    TimestampNs timestamp = 0;
    double ltp = 0.0;
    std::optional<double> delta, gamma, theta, vega, rho;
};
```

Use `Chart::updateOptionGreeks(values)` to merge timestamped Greeks, or
`Chart::setOptionGreeks(rows)` to replace the full history. Read it with
`Chart::optionGreeks()`; the returned view provides `rows()` and `at(timestamp)`.

For a single option set on a chart, `Chart::updateStrikeLtp(strike, timestamp,
ltp)` is the light LTP-only path. `Chart::updateStrikeData(strike, timestamp,
ltp, delta, gamma, theta, vega, rho)` merges available Greeks too. Read one
strike with `Chart::strikeData(strike)`, or all strikes with
`Chart::strikeDataSnapshot()`.

## N-level bid/ask market depth

```cpp
struct MarketDepthLevel {
    double price = 0.0;
    double bidSize = 0.0;
    double askSize = 0.0;
    // Optional provider order counts; -1 means "not supplied".
    // Zero is a real empty count. Three-field aggregate initialization keeps
    // working and leaves both at -1.
    std::int32_t bidOrders = -1;
    std::int32_t askOrders = -1;
};
```

Provide the complete current book on every refresh; any number of bid and ask
levels is supported. Encode bids as `{price, size, 0}` and asks as
`{price, 0, size}`. If both sides have size at the same price, they may share
one row. Preserve real level counts and order counts; never pad a short book to
a fixed size and never invent missing levels. A provider that publishes 5 real
levels in a 20-level feed sends 5, not 20. Providers that omit order counts
leave `bidOrders`/`askOrders` at `-1`; a real zero count stays `0`.

Reuse a vector and pass it as a span; `Chart::updateMarketDepth(span)` copies the
snapshot before returning. Prices that are non-finite are dropped; negative or
non-finite sizes become zero; duplicate prices are combined. Duplicate rows add
sizes and add order counts only when both sides supplied a count.
Read the current immutable book with `Chart::marketDepth()`, whose view exposes
`levels()` and `revision()`.

`common::DepthBook` implements this normalization for adapters, including
full-book replacement and index-stable partial updates:

```cpp
vc::brokers::common::DepthBook book(20, 20);
book.replace(combinedSnapshot);                 // full book from any row count
book.applyPartial(vc::brokers::common::DepthBook::Side::Bid,
                  2, changedBidLevels);         // index 0 = best bid
publishMarketDepth(book.levels());
```

## BrokerAdapter option/depth callbacks

`BrokerAdapter` defines `BrokerDataCallbacks` for these optional pushed streams:

```cpp
struct BrokerDataCallbacks {
    std::function<void(const OptionQuoteUpdate&)> optionQuote;
    std::function<void(const OptionFlowTrade&)> optionTrade;
    std::function<void(const OptionGreeks&)> optionGreeks;
    std::function<void(double strike, TimestampNs timestamp, double ltp)> strikeLtp;
    std::function<void(double strike, TimestampNs timestamp, double ltp,
                       const std::optional<double>& delta,
                       const std::optional<double>& gamma,
                       const std::optional<double>& theta,
                       const std::optional<double>& vega,
                       const std::optional<double>& rho)> strikeData;
    std::function<void(std::span<const MarketDepthLevel>)> marketDepth;
};
```

The host installs callbacks through `BrokerManager::Connection::setDataCallbacks`
and should call `clearDataCallbacks()` before destroying their target chart.
Inside a child adapter, publish parsed data with the matching protected helper:
`publishOptionTrade`, `publishOptionQuote`, `publishOptionGreeks`, `publishStrikeLtp`,
`publishStrikeData`, or `publishMarketDepth`. The depth span only needs to stay
valid during the synchronous callback. Ordinary trades use the generation-
scoped `MarketDataSource::LiveCallback` instead.

`OptionFlowTrade` is the broker-neutral real-time options-flow event. Adapters
should set its exchange timestamp, option right, trade price, contract quantity,
contract multiplier, contract ID, and underlying symbol/key. Set bid and ask
when the provider supplies a usable quote; leave them at zero when depth is
missing. Quantity must be expressed in contracts, so premium remains
`price × quantity × multiplier` across brokers. The flow tool labels the
result as observed stream data because brokers may coalesce or omit executions.
