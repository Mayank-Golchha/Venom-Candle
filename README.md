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

## Tools menu

Open **Tools** in the chart's top bar to switch the selected chart pane to a market tool. Use the **+** button beside a tool to open it in a separate window instead. A pane shows one tool at a time; tools in other panes can stay open. Options tools appear only when the selected broker supports options data.

| Tool | What it shows |
| --- | --- |
| Chart | Returns the selected pane to its candlestick chart. |
| DOM (Depth of Market) | A price ladder of available bids and asks, including displayed size and order counts when the data feed provides them. The current market price is highlighted. Some instruments or feeds do not provide market depth. |
| Time & Sales | Recent trades with time, price, size, and an estimated buy/sell side. The side is inferred from quotes or the tick rule; it is not a broker-confirmed trade classification. |
| Options Chain | Calls and puts organized by expiry and strike, with last price, open interest and its change, implied volatility, and option Greeks such as delta, gamma, theta, vega, and rho. |
| Options Flow | Captures premium movement in subscribed option contracts and summarizes call/put premiums, net premium drift, and flow skew over time. It starts collecting when opened, does not backfill earlier trades, and its completeness depends on the broker feed. |
| Option Heatmap | Compares option data across strikes and expiries using metrics such as gamma, delta, vega, vanna, charm, theta, rho, open interest, and implied volatility. |
| Vanna / Charm Exposure | Estimates vanna and charm exposure by underlying and expiry. It offers dealer-sign and normalization choices, plus time-to-expiry weighting. The estimates use a Black–Scholes model with zero interest rates and dividends. |
| Straddle / Strangle Chart | Charts the combined premium of a selected call-and-put pair over time. Choose the underlying, expiry, strike pair, and displayed price field. |

Live results require a connected broker and the relevant market data. An empty panel can mean the broker has not supplied that data yet or does not support it for the selected instrument.

## Market dashboard and scanner

The dashboard brings index and sector movement, stock-flow views, and scanner screens together. Scanner results and live panels depend on the connected broker and available market data.

![Indian market dashboard with index cards, stock flows, and scanner results](assets/dashboard.png)

## Broker support and integration status

The broker login screen currently lists Angel One, Fyers, Zerodha, Dhan, and Groww. Angel One and Fyers have been tested. The remaining broker integrations are still in testing:

| Broker | Status |
| --- | --- |
| Angel One | Tested. |
| Fyers | Tested. |
| Zerodha | Testing in progress. |
| Dhan | Testing in progress. |
| Groww | Testing in progress. |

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

**Windows testing pre-release:** [Download VenomCandle v0.1.0](https://github.com/Mayank-Golchha/Venom-Candle/releases/tag/v0.1.0) for the installer, portable ZIP, source archive, and SHA256 checksums. The release is marked as a pre-release because validation on a clean Windows 10/11 machine is still pending. It has been exercised on the developer workstation; please use the included clean-Windows test guide and report issues.

### Download and run without programming tools

1. Open the [VenomCandle v0.1.0 release page](https://github.com/Mayank-Golchha/Venom-Candle/releases/tag/v0.1.0).
2. Download either the [Windows installer](https://github.com/Mayank-Golchha/Venom-Candle/releases/download/v0.1.0/VenomCandle-Setup.exe) or the [portable ZIP](https://github.com/Mayank-Golchha/Venom-Candle/releases/download/v0.1.0/VenomCandle-0.1.0-win-x64-portable.zip). If you are on the release page, expand **Assets** if its file list is collapsed.
3. For the installer, open `VenomCandle-Setup.exe` and follow the setup steps. Start the app from the Windows Start Menu by searching for **VenomCandle**.
4. For the portable version, extract the entire ZIP to a folder, then run `VenomTerminal.exe` inside that folder. Keep the other files beside it.

The repository's **Code → Download ZIP** option downloads source files for developers, not the ready-to-run Windows app. The `.exe` by itself is not a complete app. This v0.1.0 is a testing pre-release; report problems using the release test guide and do not share broker passwords, API keys, or tokens.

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

This project is released under the [MIT License](LICENSE).

---

<p align="center"><sub>Venom Candle — desktop charting, trading tools, and market analysis for Indian markets.</sub></p>
