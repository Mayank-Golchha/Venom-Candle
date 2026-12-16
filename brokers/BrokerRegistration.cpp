#include "BrokerRegistration.h"

#include <memory>
#include <mutex>

#include "brokers/BrokerRegistry.h"

#include "AngelOneAdapter.h"
#include "FyersAdapter.h"

namespace vc::brokers {

void registerBuiltInBrokers() {
    static std::once_flag once;
    std::call_once(once, [] {
        auto& registry = BrokerRegistry::instance();
        registry.add("angelone", [] {
            return std::unique_ptr<BrokerAdapter>(std::make_unique<AngelOneAdapter>());
        });
        registry.add("fyers", [] {
            return std::unique_ptr<BrokerAdapter>(std::make_unique<FyersAdapter>());
        });
    });
}

} // namespace vc::brokers
