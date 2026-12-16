// Minimal host integration for the Angel One adapter.
//
// Shows: BrokerManager registration, Chart::setMarket(), wiring
// BrokerDataCallbacks to the chart, and safe shutdown ordering.
// Build: see brokers/angelone/README.md. This file is an example, not part of
// the angelone library target.
//
// No credentials are embedded; read them from env / a secrets store.
#include <cstdlib>
#include <iostream>
#include <optional>
#include <span>
#include <string>

#include "charts/Chart.h"                 // vc::Chart
#include "core/Config.h"                  // vc::ChartConfig
#include "data/MarketDepth.h"             // vc::MarketDepthLevel
#include "data/OptionChain.h"             // vc::OptionQuoteUpdate
#include "data/OptionGreeks.h"            // vc::OptionGreeks
#include "brokers/BrokerManager.h"        // vc::brokers::BrokerManager

#include "AngelOneAdapter.h"              // vc::brokers::AngelOneAdapter

static std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string{};
}

int main() {
    // ---- 1. Configure authentication (host supplies; never hardcode) ----
    vc::brokers::AngelOneConfig config;
    config.credentials.apiKey      = env("ANGELONE_API_KEY");      // SmartAPI app key
    config.credentials.clientCode  = env("ANGELONE_CLIENT_CODE");  // trading account id
    config.credentials.jwtToken    = env("ANGELONE_JWT_TOKEN");    // from login
    config.credentials.refreshToken = env("ANGELONE_REFRESH_TOKEN");
    config.credentials.feedToken   = env("ANGELONE_FEED_TOKEN");   // from login
    // Alternative: adapter.loginWithPassword(clientCode, password, totp)
    // (reads secrets from your secret store; not persisted by the adapter).

    vc::brokers::AngelOneAdapter angelOne(config);

    // Preferred: local credentials.json (git-ignored). Any fields present
    // override the env-provided values; the file is never logged.
    if (!angelOne.loadCredentials()) {
        std::cerr << "credentials.json not used: " << angelOne.lastCredentialError()
                  << " (falling back to environment values)\n";
    }
    // Validate authentication. Uses jwt/feed tokens when present, otherwise
    // performs one password+TOTP login. The WebSocket opens on first subscribe.
    if (!angelOne.connect()) {
        std::cerr << "Angel One connect failed: " << angelOne.lastCredentialError() << "\n";
        return 1;
    }

    // ---- 2. Register with BrokerManager ---------------------------------
    vc::brokers::BrokerManager brokers;
    if (!brokers.add(angelOne)) {
        std::cerr << "failed to register broker\n";
        return 1;
    }
    auto* connection = brokers.connection("angelone");
    if (!connection) return 1;

    // ---- 3. A chart -----------------------------------------------------
    vc::ChartConfig chartConfig;
    chartConfig.symbol = "RELIANCE";
    chartConfig.timeframe = vc::Timeframe::minutes(1);
    vc::Chart chart(chartConfig);

    // ---- 4. Wire BrokerDataCallbacks (option + depth streams) -----------
    // Clear callbacks before destroying the chart.
    vc::brokers::BrokerDataCallbacks updates;
    updates.optionQuote = [&chart](const vc::OptionQuoteUpdate& q) { chart.updateOptionQuote(q); };
    updates.optionGreeks = [&chart](const vc::OptionGreeks& g) { chart.updateOptionGreeks(g); };
    updates.strikeLtp = [&chart](double strike, vc::TimestampNs time, double ltp) {
        chart.updateStrikeLtp(strike, time, ltp);
    };
    updates.strikeData = [&chart](double strike, vc::TimestampNs time, double ltp,
                                  const std::optional<double>& delta, const std::optional<double>& gamma,
                                  const std::optional<double>& theta, const std::optional<double>& vega,
                                  const std::optional<double>& rho) {
        chart.updateStrikeData(strike, time, ltp, delta, gamma, theta, vega, rho);
    };
    updates.marketDepth = [&chart](std::span<const vc::MarketDepthLevel> levels) {
        chart.updateMarketDepth(levels); // full N-level snapshot replaces book
    };
    connection->setDataCallbacks(std::move(updates));

    // ---- 5. Start market: history + live through the connection ---------
    vc::Instrument instrument;
    instrument.id = env("ANGELONE_SYMBOL_TOKEN");      // stable broker token (Instrument::id)
    instrument.symbol = "RELIANCE-EQ";                 // Angel One trading symbol
    instrument.exchange = "NSE";                       // NSE/NFO/BSE/BFO/MCX/...
    instrument.name = "Reliance Industries";
    // If instrument.id is empty, the adapter resolves the token via searchScrip (libcurl).

    // chart.setMarket(...) calls connection->subscribeLive(instrument,...) +
    // requestHistory(...) and unsubscribes the previous generation.
    chart.setMarket(instrument, *connection);

    // Optional: pull option Greeks (REST) for an F&O underlying; published via
    // BrokerDataCallbacks above.
    // angelOne.requestOptionGreeks("BANKNIFTY", "25JAN2024", "NFO:BANKNIFTY");

    // ---- your app runs; live ticks flow to the chart automatically ------

    // ---- 6. Orderly shutdown -------------------------------------------
    connection->clearDataCallbacks();   // stop pushes to the chart first
    angelOne.disconnect();              // close the live transport
    angelOne.shutdown();                // no callbacks after this returns
    brokers.remove("angelone");
    return 0;
}
