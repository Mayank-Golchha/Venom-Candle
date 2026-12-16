#pragma once

#include <memory>
#include <string_view>

namespace vc::brokers { class BrokerAdapter; }

namespace vc::terminal {

bool brokerAdapterAvailable(std::string_view id) noexcept;
std::unique_ptr<vc::brokers::BrokerAdapter> createBrokerAdapter(std::string_view id);

} // namespace vc::terminal
