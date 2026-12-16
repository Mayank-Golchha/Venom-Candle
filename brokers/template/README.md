# New broker adapter starter

This directory is a complete, provider-neutral starter. It contains a compiling
adapter skeleton, a CMake target, a credential schema and metadata. Use it to
start a real broker; replace every `TODO` and vendor placeholder.

## 1. Copy and rename

```text
brokers/template/  ->  brokers/<broker-id>/
ExampleAdapter.*   ->  <BrokerName>Adapter.*
```

Update:

- `CMakeLists.txt`: rename `project(example_broker)` and target `example` to the
  stable broker id.
- `broker.json`: display name and tagline.
- `credentials.schema.json` and `credentials.json`: provider login fields.
- `logo.svg`: provider logo.
- `ExampleAdapter.h/.cpp`: broker id, display name, logo path and endpoints.
- `brokers/BrokerRegistration.cpp`: add one factory line (or use
  `VC_REGISTER_BROKER` in the adapter translation unit).

The aggregate `brokers/CMakeLists.txt` automatically builds a broker folder that
contains a `CMakeLists.txt`; this `template/` folder is excluded until copied.

## 2. Implement the contract

The skeleton already implements the required methods. Keep their names and
signatures; other projects depend on the shared interface:

```cpp
class ExampleBroker final : public vc::brokers::BrokerAdapter {
public:
    std::string_view brokerId() const noexcept override;
    std::string_view displayName() const noexcept override;
    std::string_view logoPath() const noexcept override;

    void requestHistory(const vc::MarketHistoryRequest& request,
                       HistoryCallback callback) override;
    void subscribeLive(const std::string& symbol, std::uint64_t generation,
                       LiveCallback callback) override;
    void subscribeLive(const vc::Instrument& instrument, std::uint64_t generation,
                       LiveCallback callback) override;
    void unsubscribe(std::uint64_t generation) noexcept override;
};
```

Required behavior:

- `requestHistory` returns promptly and invokes its callback asynchronously.
- Every callback receives the request/subscription generation unchanged.
- `unsubscribe(generation)` stops future live callbacks for that generation.
- Ticks map to `vc::Tick`; no unbounded tick history is retained.
- `shutdown()` is safe to call more than once and no callback runs after it.

Override `capabilities()` and declare only what the provider really offers.
`maxBidDepth`/`maxAskDepth` are maxima; `supportsVariableDepth` means a smaller
book is valid. Never pad missing levels or invent order counts.

## 3. Authentication and credentials

The template's `connectWithCredentials(std::string_view, std::string&)` parses
the broker's raw `credentials.json` and validates required fields without
logging secrets. Replace the field names with the provider's documented ones.
Keep real credentials out of source control; the parent `brokers/.gitignore`
ignores `credentials.json`.

## 4. Transport and decoding

Use the shared components under `brokers/common/`:

- `WebSocketClient` for TLS/plain WebSocket, reconnect/backoff, heartbeat and
  re-subscribe after reconnect.
- `RestClient` for HTTP, timeouts, cancellation headers and bounded async work.
- `DepthBook` for variable-depth snapshots and index-based partial updates.
- `RateLimiter` for provider request pacing.
- `SubscriptionRegistry` for generation-scoped subscription bookkeeping.
- `HistoryChunker`, `JsonHelpers`, `Totp` for range planning, optional JSON
  fields and TOTP login.

The provider's JSON/binary layout must stay in this broker directory. Publish
normalized values with the `publish...` helpers on `BrokerAdapter`; the host
connects those callbacks to the chart through
`BrokerManager::Connection::setDataCallbacks()`.

For depth, add every real bid as `{price, size, 0}` and every ask as
`{price, 0, size}`, preserving the provider order counts in
`bidOrders`/`askOrders` (`-1` when unavailable). Reuse a vector/spans and send a
replacement snapshot on each refresh. The callback span only needs to remain
valid during the call.

## 5. History range safety

Split requests below the provider's published per-request limit and leave a
documented safety margin for inclusive or rounded endpoints. Apply the same cap
to initial and incremental history. See `../API_REFERENCE.md` for the shared
rule.

## 6. Build and test

```sh
cmake -S brokers/<broker-id> -B build/<broker-id> -G Ninja \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64
cmake --build build/<broker-id>
```

Add protocol/adapter tests under `tests/` following
`angelone/tests/`. Keep them offline: inject a closed local URL or fake
transport, exercise invalid messages, generation lifecycle, reconnect and
unsupported capabilities, and never require real credentials.
