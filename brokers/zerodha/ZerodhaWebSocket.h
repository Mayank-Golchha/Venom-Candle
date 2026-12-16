// Zerodha uses the broker-neutral WebSocket transport unchanged: the socket is
// TLS with JSON text control frames and binary market-data frames. All
// Kite-specific decoding lives in ZerodhaProtocol and ZerodhaAdapter.
#pragma once

#include "brokers/common/WebSocketClient.h"

namespace vc::brokers::zerodha {

using ZerodhaWebSocket = vc::brokers::common::WebSocketClient;

} // namespace vc::brokers::zerodha
