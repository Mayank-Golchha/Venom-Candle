// Fyers uses the broker-neutral WebSocket transport unchanged: the socket is
// TLS + text/binary frames, while the Fyers-specific protobuf/JSON handling
// lives in FyersProtocol and FyersAdapter.
#pragma once

#include "brokers/common/WebSocketClient.h"

namespace vc::brokers::fyers {

using FyersWebSocket = vc::brokers::common::WebSocketClient;

} // namespace vc::brokers::fyers
