#include "engine_api/ApiServer.h"

#include <charconv>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <string_view>

namespace {
vc::engine_api::ApiServer* g_server = nullptr;

void handleSignal(int)
{
    if (g_server) g_server->stop();
}

bool parsePort(std::string_view text, std::uint16_t& port)
{
    unsigned value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value == 0 || value > 65535)
        return false;
    port = static_cast<std::uint16_t>(value);
    return true;
}
}

int main(int argc, char** argv)
{
    vc::engine_api::ServerConfig config;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            std::cout << "VenomCandle Engine API server\n"
                      << "Usage: VenomCandleServer [--port PORT]\n"
                      << "Binds to 127.0.0.1. Default port: 8765.\n";
            return 0;
        }
        if (arg == "--port" && i + 1 < argc) {
            if (!parsePort(argv[++i], config.port)) {
                std::cerr << "Invalid port; expected an integer from 1 to 65535.\n";
                return 2;
            }
            continue;
        }
        std::cerr << "Unknown or incomplete argument: " << arg << '\n';
        return 2;
    }

    vc::engine_api::ApiServer server(config);
    g_server = &server;
    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);
    const int result = server.run();
    g_server = nullptr;
    return result;
}
