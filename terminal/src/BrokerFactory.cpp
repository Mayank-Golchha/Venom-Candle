#include "BrokerFactory.h"

#include "AngelOneAdapter.h"
#include "FyersAdapter.h"
#include "DhanAdapter.h"
#include "ZerodhaAdapter.h"
#include "GrowwAdapter.h"

namespace vc::terminal {

bool brokerAdapterAvailable(std::string_view id) noexcept
{
    // Register additional compiled broker adapters here; terminal UI/startup
    // stays on the shared BrokerAdapter contract.
    return id == "angelone" || id == "fyers" || id == "dhan" ||
           id == "zerodha" || id == "groww";
}

std::unique_ptr<vc::brokers::BrokerAdapter> createBrokerAdapter(std::string_view id)
{
    if (id == "angelone") return std::make_unique<vc::brokers::AngelOneAdapter>();
    if (id == "fyers") return std::make_unique<vc::brokers::FyersAdapter>();
    if (id == "dhan") return std::make_unique<vc::brokers::DhanAdapter>();
    if (id == "zerodha") return std::make_unique<vc::brokers::ZerodhaAdapter>();
    if (id == "groww") return std::make_unique<vc::brokers::GrowwAdapter>();
    return {};
}

} // namespace vc::terminal
