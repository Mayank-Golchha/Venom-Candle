#pragma once

// Venom Scanner public umbrella header.
//
// The scanner is broker-, exchange-, database- and transport-independent. All
// market, fundamental and options data is supplied by the host through the
// structures in these headers. The library performs no I/O during a scan.
//
// Two complementary APIs are available:
//   • condition.h  — C++ numpy/pandas-style API (Series, Mask, Condition, ScannerBuilder)
//   • scanner.h    — string expression DSL path (fromText / fromJson)
// Both compile to the same ScannerDefinition and run through the same Scanner engine.

#include "venom/scanner/config.h"
#include "venom/scanner/custom_scanners/gex_absorption_scanner.h"
#include "venom/scanner/custom_scanners/returns_scanner.h"
#include "venom/scanner/custom_scanners/session_breakout_scanner.h"
#include "venom/scanner/events.h"
#include "venom/scanner/expression.h"
#include "venom/scanner/fundamentals.h"
#include "venom/scanner/history.h"
#include "venom/scanner/incremental.h"
#include "venom/scanner/indicators.h"
#include "venom/scanner/market_data.h"
#include "venom/scanner/options.h"
#include "venom/scanner/ranking.h"
#include "venom/scanner/realtime.h"
#include "venom/scanner/result.h"
#include "venom/scanner/scanner.h"
#include "venom/scanner/serialize.h"
#include "venom/scanner/subscriptions.h"
#include "venom/scanner/types.h"
#include "venom/scanner/universe.h"
// C++ condition builder (Series / Mask / Condition / ScannerBuilder).
// Included last because it depends on scanner.h types.
#include "venom/scanner/condition.h"

namespace vc::scanner {

inline constexpr const char* kVersion = "1.0.0";

} // namespace vc::scanner
