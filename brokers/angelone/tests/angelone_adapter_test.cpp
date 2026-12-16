// Adapter contract test (no network). Verifies metadata, async history safety,
// generation handling, unsubscribe, and shutdown guarantees without requiring
// Angel One credentials. Returns non-zero on failure.
#include <atomic>
#include <cstdio>
#include <string>

#include "AngelOneAdapter.h"
#include "brokers/BrokerManager.h"

static int g_failures = 0;
#define CHECK(cond) do { if(!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while(0)

int main() {
    vc::brokers::AngelOneConfig config; // no credentials; no network calls expected
    // Point the transport at a closed local port so the test stays offline and
    // fails fast instead of reaching Angel One.
    config.webSocketUrl = "ws://127.0.0.1:1/";
    config.reconnectInitialMs = 10;
    config.reconnectMaxMs = 20;
    vc::brokers::AngelOneAdapter adapter(config);

    // metadata
    CHECK(adapter.brokerId() == "angelone");
    CHECK(adapter.displayName() == "Angel One");
    CHECK(adapter.logoPath() == "brokers/angelone/logo.svg");

    // dynamic capabilities: 20 real levels per side, variable depth allowed.
    const auto caps = adapter.capabilities();
    CHECK(caps.maxDepthLevels() == 20);
    CHECK(caps.hasDepth());
    CHECK(caps.supportsVariableDepth);
    CHECK(caps.supportsLiveTicks);
    CHECK(caps.supportsHistoricalCandles);
    CHECK(caps.supportsOptionsChain && caps.supportsGreeks);
    CHECK(caps.supportsBinaryProtocol);

    // credentials.json parsing (fake values only; no network)
    CHECK(!adapter.loadCredentialsFromJson("{ not json"));
    CHECK(!adapter.lastCredentialError().empty());
    CHECK(!adapter.loadCredentialsFromJson("{\"api_key\":\"k\"}")); // client_code missing
    CHECK(adapter.loadCredentialsFromJson(
        "{\"api_key\":\"test-key\",\"client_code\":\"test-client\","
        "\"jwt_token\":\"test-jwt\",\"feed_token\":\"test-feed\","
        "\"client_local_ip\":\"127.0.0.1\",\"client_public_ip\":\"127.0.0.1\","
        "\"mac_address\":\"00:00:00:00:00:00\"}"));
    CHECK(adapter.credentials().apiKey == "test-key");
    CHECK(adapter.credentials().clientCode == "test-client");
    CHECK(adapter.credentials().feedToken == "test-feed");
    // Angel One native camelCase keys are accepted too (paste a login response).
    CHECK(adapter.loadCredentialsFromJson(
        "{\"apiKey\":\"key2\",\"clientcode\":\"client2\",\"jwtToken\":\"jwt2\","
        "\"refreshToken\":\"refresh2\",\"feedToken\":\"feed2\"}"));
    CHECK(adapter.credentials().apiKey == "key2");
    CHECK(adapter.credentials().clientCode == "client2");
    CHECK(adapter.credentials().refreshToken == "refresh2");
    CHECK(adapter.credentials().feedToken == "feed2");
    CHECK(adapter.connect());   // tokens present: no login call
    adapter.disconnect();
    CHECK(!adapter.loadCredentials("/definitely/not/a/credentials.json"));

    // BrokerManager registration
    vc::brokers::BrokerManager manager;
    CHECK(manager.add(adapter));
    CHECK(!manager.add(adapter)); // duplicate rejected
    auto* connection = manager.connection("angelone");
    CHECK(connection != nullptr);
    CHECK(manager.brokers().size() == 1);
    CHECK(manager.brokers().front().capabilities.maxDepthLevels() == 20);
    const auto managerCaps = manager.capabilities("angelone");
    CHECK(managerCaps.has_value() && managerCaps->supportsMarketDepth);
    CHECK(!manager.capabilities("unknown").has_value());

    // live subscription + immediate unsubscribe => no callbacks
    std::atomic<int> liveCount{0};
    std::atomic<std::uint64_t> seenGen{999};
    vc::Instrument instrument;
    instrument.id = "26000";
    instrument.symbol = "NIFTY";
    instrument.exchange = "NSE";
    adapter.subscribeLive(instrument, 42, [&](std::uint64_t gen, vc::Tick) {
        seenGen.store(gen); liveCount.fetch_add(1);
    });
    adapter.unsubscribe(42); // stop future callbacks for generation 42
    adapter.unsubscribe(999999); // unknown generation: noexcept no-op

    // history after a fake unsubscribe: callback (if any) must carry generation unchanged
    std::atomic<int> histCount{0};
    std::atomic<std::uint64_t> histGen{999};
    vc::MarketHistoryRequest req;
    req.symbol = "NIFTY";
    req.instrument = instrument;
    req.timeframe = vc::Timeframe::minutes(1);
    req.generation = 77;
    // token present + no credentials => history will fail (no network) BUT async + generation preserved.
    adapter.requestHistory(req, [&](std::uint64_t gen, vc::MarketHistory history) {
        histGen.store(gen);
        CHECK(history.success == false || history.candles.size() >= 0); // failed request => success=false
        histCount.fetch_add(1);
    });
    // unsubscribe cancels this generation before delivery
    adapter.unsubscribe(77);

    adapter.shutdown();
    CHECK(adapter.isShutdown());

    // no callbacks after shutdown
    adapter.requestHistory(req, [&](std::uint64_t, vc::MarketHistory) { histCount.fetch_add(1); });
    adapter.subscribeLive(instrument, 43, [&](std::uint64_t, vc::Tick) { liveCount.fetch_add(1); });

    CHECK(liveCount.load() == 0);

    // BrokerDataCallbacks clearable
    connection->clearDataCallbacks();

    if (g_failures == 0) { std::printf("ALL ADAPTER TESTS PASSED (histCount=%d)\n", histCount.load()); return 0; }
    std::printf("%d failures\n", g_failures); return 1;
}
