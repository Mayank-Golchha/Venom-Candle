<div align="center">
  <img src="VenomCandleChartingLib/assets/appImages/venom-candle-256.png" alt="Venom Candle logo" width="112" />
  <h1>Venom Candle</h1>
  <p><strong>A desktop trading terminal and charting platform for Indian markets.</strong></p>
  <p>GPU-accelerated charts · Market scanners · Options analytics · Multi-chart layouts</p>
</div>

<p align="center">
  <a href="#charting-and-workspaces">Charts</a> ·
  <a href="#technical-indicators">Indicators</a> ·
  <a href="#getting-started">Getting started</a> ·
  <a href="#broker-support-and-integration-status">Brokers</a>
</p>

Venom Candle is a Windows desktop trading terminal and technical-analysis platform for Indian markets, including NSE and BSE workflows. Built with C++20, SDL3, Vulkan, and Dear ImGui, it brings interactive candlestick and footprint charts, technical indicators, drawing tools, a market scanner, options analytics, and multi-chart workspaces into one application.

The project is designed around Indian markets and broker connections, with a standalone chart demo for trying the charting interface without connecting an account.

> **Project status:** Active development. Screenshots are illustrative; market values and dates shown in them may be stale.

## Charting and workspaces

The charting interface provides interactive candlesticks, crosshair, zoom and pan, drawing tools, indicators, and chart-linked market panels.

![Venom Candle Indian stock charting terminal with candlesticks and EMA](assets/normal_chart.png)

### Show up to five charts at once

Workspace presets support one, two, three, four, or **up to five chart panels**. The five-panel presets place one full-height chart on the left or right and four equal-sized charts in the other two columns. Each column has the same width, making it easy to compare symbols or timeframes side by side.

![Five simultaneous stock charts in a Venom Candle multi-chart layout](assets/5_charts.png)

### Layout tools

The workspace brings chart layouts and trading tools together for quick access while analyzing markets.

![Venom Candle workspace layout with tools](assets/5_layout_with_tools.png)

### Volume and time profiles

Draw a fixed-range volume profile over a selected price and time range. The profile can show buy/sell delta, total volume, POC, VAH, and VAL. The Time Profile indicator adds a time-at-price view to the chart.

![Fixed-range volume profile with buy and sell volume, POC, VAH, and VAL](assets/drawing_tool.png)

## Technical indicators

Indicators can be added as chart overlays or separate panes. The built-in menu currently includes:

| Indicator | Short description |
| --- | --- |
| SMA | Simple moving average for smoothing price. |
| EMA | Exponential moving average that responds faster to recent prices. |
| Bollinger Bands | Volatility bands around a moving average. |
| VWAP | Volume-weighted average price. |
| Delta Profile | Buy/sell volume delta distributed across price levels. |
| Time Profile | Time-at-price distribution with profile levels. |
| Limit Order | Displays limit-order activity on the chart. |
| Liquidity Heatmap | Visualizes liquidity across price levels. |
| GEX Heatmap | Maps options gamma exposure by level. |
| OI Walls | Highlights notable open-interest concentrations. |
| OI Profile | Shows open interest across price levels. |
| Big Trades | Highlights large trades and order-flow activity. |
| Lorentzian Classification | Experimental machine-learning price classification overlay. |
| Venom 930 Breakout | Opening-range breakout levels based on the first 30 minutes. |
| Volume | Shows traded volume in a separate pane. |
| Volume Delta | Shows net buy-versus-sell volume in a pane. |
| RSI | Momentum oscillator for relative strength. |
| MACD | Trend and momentum indicator with signal and histogram. |
| Order Flow Imbalance | Visualizes imbalance in observed order flow. |
| Split CVD | Compares cumulative buying and selling volume. |

![Venom Candle technical indicator list, including chart overlays and pane indicators](assets/indicators.png)

## Market dashboard and scanner

The dashboard brings index and sector movement, stock-flow views, and scanner screens together. Scanner results and live panels depend on the connected broker and available market data.

![Indian market dashboard with index cards, stock flows, and scanner results](assets/dashboard.png)

## Broker support and integration status

The broker login screen currently lists Angel One, Fyers, Zerodha, Dhan, and Groww. Integration status differs by provider:

| Broker | Status |
| --- | --- |
| Angel One | Integration testing completed. |
| Fyers | Integration testing completed. |
| Zerodha | Development and testing are in progress. |
| Dhan | Development and testing are in progress. |
| Groww | Development and testing are in progress. |

The app's broker list does not imply that every adapter is production-ready. Data access and available features depend on each broker's API and account permissions.

![Broker selection screen for Angel One, Fyers, Zerodha, Dhan, and Groww](assets/brokers.png)

Connect with your own broker API credentials. Keep credential files, API secrets, access tokens, and personal account information private; never commit them or include them in screenshots.

## Pine-inspired indicator editor

Write and compile supported custom indicators, then add them to a chart. The scripting engine is a project-specific subset and does not provide full TradingView Pine Script compatibility.

![Pine-inspired custom indicator editor with compile and add-to-chart controls](assets/pine_editor.png)

## More features

- **Drawing tools:** Trend lines, horizontal levels, ranges, Fibonacci tools, volume profiles, rulers, and chart annotations.
- **Options analytics:** Options chain, options flow, heatmap, straddle chart, and Vanna/Charm panels when supported by the broker data feed.
- **Market panels:** DOM, Time & Sales, and replay tools.
- **Standalone demo:** Run the charting interface with demo data without connecting a broker.

## Getting started

### For Windows users

The easiest option for non-programmers is a **prebuilt Windows ZIP** attached to a GitHub Release. Extract the complete ZIP and run `VenomTerminal.exe` or the standalone demo included in that release.

This source checkout does not yet include a self-contained installer or release ZIP. The executable depends on its runtime DLLs and the adjacent configuration, font, shader, and other asset files, so sharing the `.exe` by itself will not make a portable app. Package those files together in a release archive.

### Try the standalone chart demo

The standalone chart app uses demo data and does not require broker credentials. Build it from an **MSYS2 UCRT64** shell opened in the project folder:

```sh
cmake -S VenomCandleChartingLib -B build/chart-demo -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64
cmake --build build/chart-demo --target VenomCandle
./build/chart-demo/bin/VenomCandle.exe
```

### Build the broker-connected terminal

Install [MSYS2](https://www.msys2.org/), open its **UCRT64** terminal, then install the C++ toolchain and libraries:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-toolchain \
  mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-sdl3 mingw-w64-ucrt-x86_64-vulkan \
  mingw-w64-ucrt-x86_64-freetype mingw-w64-ucrt-x86_64-shaderc \
  mingw-w64-ucrt-x86_64-libpng mingw-w64-ucrt-x86_64-curl \
  mingw-w64-ucrt-x86_64-openssl mingw-w64-ucrt-x86_64-boost \
  mingw-w64-ucrt-x86_64-libwebsockets mingw-w64-ucrt-x86_64-cjson
```

From the project folder, configure, build, and run the terminal:

```sh
cmake -S terminal -B build/terminal -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64
cmake --build build/terminal --target VenomTerminal
./build/terminal/bin/VenomTerminal.exe
```

Keep the UCRT64 terminal open while running the application so the required runtime libraries are available on `PATH`.

## Technology

- **C++20** application and market-data components
- **SDL3** desktop window and input
- **Vulkan** chart rendering
- **Dear ImGui** interface
- **CMake + Ninja** build system

## Project documentation

- [Chart engine and demo](VenomCandleChartingLib/README.md)
- [Engine API and Desktop Host Bridge design](VenomCandleChartingLib/engine_api/README.md)
- [Desktop Host Bridge architecture](VenomCandleChartingLib/engine_api/DESKTOP_HOST_BRIDGE.md)
- [Broker adapters](brokers/README.md)
- [Broker-connected terminal](terminal/README.md)
- [Pine-inspired script engine](PineScriptEngine/README.md)

## License

This checkout does not currently include a project-level license file. Check with the project owner before reusing or redistributing the source code.

---

<p align="center"><sub>Venom Candle — desktop charting, trading tools, and market analysis for Indian markets.</sub></p>
