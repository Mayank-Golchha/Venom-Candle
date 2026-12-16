#pragma once

#include <cstdint>
#include <memory>

namespace vc::engine_api {

struct ServerConfig {
    std::uint16_t port = 8765;
    int workerThreads = 2;
};

class ApiServer {
public:
    explicit ApiServer(ServerConfig config = {});
    ~ApiServer();

    ApiServer(const ApiServer&) = delete;
    ApiServer& operator=(const ApiServer&) = delete;

    // Runs the asynchronous accept and I/O loop until stop() is called.
    int run();
    void stop() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vc::engine_api
