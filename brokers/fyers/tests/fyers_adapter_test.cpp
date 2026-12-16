#include "FyersAdapter.h"

#include <cassert>
#include <string>

int main() {
    vc::brokers::FyersConfig config;
    config.tbtSocketUrl = "wss://127.0.0.1:1/unused";
    vc::brokers::FyersAdapter adapter(config);

    assert(adapter.brokerId() == "fyers");
    assert(adapter.displayName() == "Fyers");

    const auto caps = adapter.capabilities();
    assert(caps.maxBidDepth == 50);
    assert(caps.maxAskDepth == 50);
    assert(caps.hasDepth());
    assert(caps.supportsLiveTicks);
    assert(caps.supportsMarketDepth);
    assert(caps.supportsVariableDepth);
    assert(caps.supportsHistoricalCandles);
    assert(caps.supportsOptionsChain);
    assert(caps.supportsGreeks);
    assert(caps.supportsBinaryProtocol);

    std::string error;
    assert(!adapter.connectWithCredentials("{}", error));
    assert(!error.empty());

    assert(adapter.connectWithCredentials(
        R"({"client_id":"APP123-100","access_token":"tok123"})", error));
    assert(error.empty());

    adapter.shutdown();
    assert(adapter.isShutdown());
    return 0;
}
