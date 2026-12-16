#pragma once

#include "brokers/BrokerManager.h"

namespace vc::ui {

// Shows the broker-backed instrument dashboard and returns the instrument
// chosen by search or by clicking a row. Closing the window returns false.
bool runDashboard(vc::brokers::BrokerManager::Connection& connection,
                  vc::Instrument& selectedInstrument);

} // namespace vc::ui
