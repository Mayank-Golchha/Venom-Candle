#pragma once

#include <boost/json.hpp>

#include <chrono>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace vc::engine_api {

class HostBridgeServer {
public:
    HostBridgeServer();
    ~HostBridgeServer();
    HostBridgeServer(const HostBridgeServer&) = delete;
    HostBridgeServer& operator=(const HostBridgeServer&) = delete;

    void start();
    void stop() noexcept;
    [[nodiscard]] bool online() const noexcept;
    [[nodiscard]] bool supports(std::string_view command) const;
    [[nodiscard]] std::vector<std::string> hostCapabilities() const;
    [[nodiscard]] std::vector<boost::json::object> takeEvents();
    boost::json::object invoke(std::string_view command, const boost::json::object& payload,
                               std::chrono::milliseconds timeout = std::chrono::seconds(5));

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vc::engine_api
