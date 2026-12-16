// Dhan uses the broker-neutral WebSocket transport unchanged: the socket is
// TLS with JSON text control frames and binary market-data frames. All
// Dhan-specific decoding lives in DhanProtocol and DhanAdapter.
#pragma once

#include "brokers/common/WebSocketClient.h"

namespace vc::brokers::dhan {

using DhanWebSocket = vc::brokers::common::WebSocketClient;

} // namespace vc::brokers::dhan
