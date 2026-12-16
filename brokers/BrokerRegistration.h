#pragma once

namespace vc::brokers {

// Registers every compiled broker adapter with BrokerRegistry. This is the
// single central list a host needs to call; add one factory line here when a
// new broker component is added to the build.
void registerBuiltInBrokers();

} // namespace vc::brokers
