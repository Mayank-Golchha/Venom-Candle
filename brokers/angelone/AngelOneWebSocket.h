// Angel One SmartStream V2 WebSocket transport.
//
// The reusable transport now lives in brokers/common/WebSocketClient. Angel One
// keeps only its URL, authentication headers, heartbeat text, re-subscribe
// payloads and binary protocol decoder. The public AngelOneWebSocket name is
// preserved as an alias so existing host/integration code keeps compiling.
#pragma once

#include "brokers/common/WebSocketClient.h"

namespace vc::brokers::angelone {

using AngelOneWebSocket = vc::brokers::common::WebSocketClient;

} // namespace vc::brokers::angelone
