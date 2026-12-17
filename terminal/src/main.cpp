#include "BrokerCatalog.h"
#include "BrokerFactory.h"
#include "LoginScreen.h"
#include "ReplayCsvAdapter.h"
#include "OptionChainConnector.h"
#include "OptionSymbols.h"
#include "../../dashboard/VenomDashboard.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "brokers/BrokerManager.h"
#include "core/Application.h"
#include "core/Config.h"
#include "core/UserPaths.h"

namespace {

std::filesystem::path executableDirectory()
{
    const char* basePath = SDL_GetBasePath();
    if (basePath == nullptr) return std::filesystem::current_path();
    // SDL returns UTF-8. Construct through u8path so MinGW does not decode it
    // using the active Windows code page (which can throw on non-ASCII paths).
    // SDL3 owns this cached string until SDL_Quit().
    const std::string utf8Path(basePath);
    const std::u8string nativeUtf8(reinterpret_cast<const char8_t*>(utf8Path.data()), utf8Path.size());
    return std::filesystem::path(nativeUtf8);
}

std::string readTextFile(const std::filesystem::path& file)
{
    std::ifstream input(file, std::ios::binary);
    if (!input) return {};
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void logStartupFailure(std::string_view stage, std::string_view detail)
{
    std::cerr << "[startup] FAILED during " << stage << ": " << detail << '\n' << std::flush;
}

void showStartupError(std::string_view title, const std::string& message)
{
    const bool videoWasInitialized=(SDL_WasInit(SDL_INIT_VIDEO)&SDL_INIT_VIDEO)!=0;
    if (!videoWasInitialized && !SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "[startup] Could not open error dialog: " << SDL_GetError() << '\n' << std::flush;
        return;
    }
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, std::string(title).c_str(), message.c_str(), nullptr))
        std::cerr << "[startup] Could not show error dialog: " << SDL_GetError() << '\n' << std::flush;
    if (!videoWasInitialized) SDL_Quit();
}

int runReplayFileMode(const std::filesystem::path& assetRoot, const std::string& file,
                      bool& fileAccepted)
{
    fileAccepted = false;
    vc::terminal::ReplayCsvAdapter adapter;
    std::string error;
    std::filesystem::path csvPath;
    try {
        const auto* utf8Begin = reinterpret_cast<const char8_t*>(file.data());
        csvPath = std::filesystem::path(std::u8string(utf8Begin, utf8Begin + file.size()));
    } catch (const std::exception& exception) {
        error = std::string("Could not read the selected file path: ") + exception.what();
        logStartupFailure("opening replay file", error);
        showStartupError("Replay Mode", error);
        return 1;
    }
    if (!adapter.open(csvPath, error) || !adapter.connectWithCredentials({}, error)) {
        logStartupFailure("opening replay file", error);
        showStartupError("Replay file not supported",
            "Choose a Venom Candle tick CSV with columns: time, ltp, top_bid, top_ask, "
            "ask_vol, bid_vol, trade_qty, recv_ts.\n\nDetails: " + error);
        return 1;
    }
    fileAccepted = true;
    vc::brokers::BrokerManager manager;
    if (!manager.add(adapter)) return 1;
    auto* connection = manager.connection("replay");
    if (!connection) return 1;

    auto configPath = vc::userConfigPath();
    if (!std::filesystem::exists(configPath)) configPath = assetRoot / "config" / "venomcandle.cfg";
    vc::AppConfig config = vc::loadConfig(configPath);
    config.window.title = "Venom Candle | Replay Mode";
    config.window.customTitleBar = true;
    config.chart.symbol = adapter.defaultChartInstrument().symbol;
    config.demo.enabled = false;
    int exitCode = 1;
    {
        vc::Application application(std::move(config), assetRoot);
        application.setMarketDataSource(connection);
        application.setInitialInstrument(adapter.defaultChartInstrument());
        application.addInstruments(adapter.chartInstruments());
        application.setReplayControls({
            [&adapter] { return adapter.playing(); },
            [&adapter](bool playing) { adapter.setPlaying(playing); },
            [&adapter] { return adapter.speed(); },
            [&adapter](double speed) { adapter.setSpeed(speed); },
            [&adapter] { return adapter.position(); },
            [&adapter] { return adapter.tickCount(); }
        });
        if (application.initialize()) exitCode = application.run();
        else logStartupFailure("replay chart initialization", "application initialization returned false");
    }
    connection->clearDataCallbacks();
    adapter.shutdown();
    manager.remove("replay");
    return exitCode;
}

} // namespace

int main()
{
    std::string startupStage = "startup";
    try {
    std::cerr << "[startup] Venom Terminal starting\n" << std::flush;
    std::filesystem::path assetRoot;
    try {
        // Resolve this before LoginScreen shuts down SDL. Re-querying the SDL
        // base path after the dashboard returns is unreliable on Windows.
        assetRoot = executableDirectory();
    } catch (const std::filesystem::filesystem_error&) {
        assetRoot = std::filesystem::current_path();
    }
    const std::filesystem::path brokersRoot = assetRoot / "brokers";
    vc::terminal::LoginResult login;
    for (;;) {
        login = {};
        startupStage = "broker login";
        std::cerr << "[startup] Waiting for broker login\n" << std::flush;
        if (!vc::terminal::runLoginScreen(brokersRoot, login)) return 0;
        if (login.brokerId != "replay") break;

        const auto path = login.values.find("file_path");
        if (path == login.values.end() || path->second.empty()) {
            showStartupError("Replay Mode", "Choose a CSV tick data file to continue.");
            continue;
        }
        bool fileAccepted = false;
        const int replayExitCode = runReplayFileMode(assetRoot, path->second, fileAccepted);
        if (fileAccepted) return replayExitCode;
        // Invalid/unsupported files return the user to the picker instead of
        // terminating the application after the error message.
    }

    const auto brokerEntries = vc::terminal::scanBrokers(brokersRoot);
    const auto selected = std::find_if(brokerEntries.begin(), brokerEntries.end(), [&](const auto& item) {
        return item.id == login.brokerId;
    });
    if (selected == brokerEntries.end() || !selected->supported) {
        logStartupFailure("broker selection", "selected broker is unavailable or unsupported");
        return 1;
    }
    std::cerr << "[startup] Broker selected: " << selected->name << '\n' << std::flush;

    const auto credentialsFile = vc::terminal::credentialsPath(*selected);
    auto savedValues = login.values;
    if (login.brokerId == "fyers") {
        // Fyers access tokens are daily. The login form has just obtained a
        // fresh auth_code, so keep old one-time/daily credentials out of disk.
        savedValues.erase("auth_code");
        savedValues.erase("access_token");
        savedValues.erase("refresh_token");
    }
    if (!vc::terminal::saveCredentialValues(credentialsFile, savedValues)) {
        logStartupFailure("saving credentials", "could not write the broker credential file");
        showStartupError("Venom Candle", "Could not save broker credentials.");
        return 1;
    }

        startupStage = "broker connection";
        auto adapter = vc::terminal::createBrokerAdapter(login.brokerId);
        if (!adapter) {
            logStartupFailure(startupStage, "could not create the selected broker adapter");
            return 1;
        }
        std::string loginError;
        std::cerr << "[startup] Connecting to broker\n" << std::flush;
        const std::string credentialsJson = login.brokerId == "fyers"
            ? vc::terminal::credentialsJson(login.values) : readTextFile(credentialsFile);
        if (!adapter->connectWithCredentials(credentialsJson, loginError)) {
            if (loginError.empty()) loginError = "Broker login failed. Check the credentials and network connection.";
            logStartupFailure(startupStage, loginError);
            showStartupError("Broker login failed", loginError);
            adapter->shutdown();
            return 1;
        }
        std::cerr << "[startup] Broker connection established\n" << std::flush;

        vc::brokers::BrokerManager manager;
        if (!manager.add(*adapter)) {
            logStartupFailure("broker registration", "broker manager rejected the adapter");
            return 1;
        }
        auto* connection = manager.connection(login.brokerId);
        if (!connection) {
            logStartupFailure("broker registration", "broker connection was not available after registration");
            return 1;
        }

        // The dashboard is the post-login landing screen. It owns only a
        // small viewport of broker subscriptions and releases them before the
        // existing chart application starts.
        vc::Instrument selectedInstrument = adapter->defaultChartInstrument();
        startupStage = "dashboard";
        std::cerr << "[startup] Opening dashboard\n" << std::flush;
        const bool dashboardSelectedSymbol = vc::ui::runDashboard(*connection, selectedInstrument);
        adapter->logLiveSubscriptionState("dashboard closed, before chart startup");
        if (!dashboardSelectedSymbol) {
            adapter->shutdown();
            connection->clearDataCallbacks();
            adapter->disconnect();
            manager.remove(login.brokerId);
            return 0;
        }

        startupStage = "loading broker instruments";
        std::vector<vc::Instrument> underlyings;
        underlyings = adapter->chartInstruments();
        const vc::Instrument defaultInstrument = selectedInstrument;

        startupStage = "loading chart configuration";
        auto configPath = vc::userConfigPath();
        if (!std::filesystem::exists(configPath)) configPath = assetRoot / "config" / "venomcandle.cfg";
        vc::AppConfig config = vc::loadConfig(configPath);
        config.window.title = "Venom Candle | " + std::string(adapter->displayName());
        config.window.startHidden = true;
        config.window.customTitleBar = true;
        if (!defaultInstrument.symbol.empty()) config.chart.symbol = defaultInstrument.symbol;
        config.demo.enabled = false;

        int exitCode = 1;
        {
            startupStage = "chart initialization";
            std::cerr << "[startup] Initializing chart application\n" << std::flush;
            vc::Application application(std::move(config), assetRoot);
            application.setMarketDataSource(connection);
            application.setInitialInstrument(defaultInstrument);
            std::vector<vc::Instrument> chartInstruments = underlyings;
            if (!defaultInstrument.symbol.empty()) chartInstruments.push_back(defaultInstrument);
            application.addInstruments(std::move(chartInstruments));
            if (application.initialize()) {
                std::cerr << "[startup] Chart application initialized\n" << std::flush;
                adapter->logLiveSubscriptionState("chart initialized");
                vc::terminal::OptionChainConnector optionChain(*adapter);
                if (auto* chart = application.chartManager().find("main"))
                    optionChain.start(*chart, *connection, underlyings);
                startupStage = "chart running";
                exitCode = application.run();
                optionChain.stop();
                // Join broker workers before the chart object is destroyed.
                adapter->shutdown();
            } else logStartupFailure(startupStage, "application initialization returned false");
        }
        connection->clearDataCallbacks();
        adapter->disconnect();
        adapter->shutdown();
        manager.remove(login.brokerId);
        return exitCode;
    } catch (const std::exception& error) {
        const std::string message = "Terminal could not start during " + startupStage + ": " + error.what();
        logStartupFailure(startupStage, error.what());
        showStartupError("Venom Candle", message);
        return 1;
    } catch (...) {
        logStartupFailure(startupStage, "unknown non-standard exception");
        return 1;
    }
}
