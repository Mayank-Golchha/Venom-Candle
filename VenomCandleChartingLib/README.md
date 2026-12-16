# VenomCandle

VenomCandle is a GPU-accelerated candlestick charting library with a desktop demo
application. Candles are drawn with a single instanced Vulkan draw call, the price
and time grid is evaluated in a fragment shader, and chart labels/crosshair are
rendered as a Dear ImGui overlay.

This first milestone implements normal candlesticks end to end:

- source-agnostic tick ingestion (`Chart::submitTick`, `Chart::submitTicks`)
- tick -> OHLC candle construction with configurable timeframes
- TradingView-style horizontal zoom/scroll, vertical zoom/pan, auto price scaling
- price/time axes with "nice" tick spacing
- lazy LOD aggregation for large series
- resizable window, vsync, high-DPI aware coordinates

## Requirements

- CMake 3.24+
- C++20 compiler (tested with GCC 16 / MSYS2 UCRT64)
- SDL3 (development package)
- Vulkan headers + loader (Vulkan 1.3 capable GPU/driver)
- FreeType
- shaderc (`glslc`) for offline SPIR-V compilation
- Ninja (recommended)

On MSYS2 UCRT64:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-gcc \
    mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-ninja \
    mingw-w64-ucrt-x86_64-sdl3 \
    mingw-w64-ucrt-x86_64-vulkan \
    mingw-w64-ucrt-x86_64-freetype \
    mingw-w64-ucrt-x86_64-shaderc
```

Dear ImGui is vendored in `external/imgui`; no system package is needed.

## Build

From an MSYS2 UCRT64 shell in the project root:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The demo executable and its runtime assets are written to `build/bin`:

```
build/bin/VenomCandle.exe
build/bin/config/venomcandle.cfg
build/bin/shaders/candles/*.spv
build/bin/shaders/grid/*.spv
```

Run it from the MSYS2 UCRT64 shell (so `SDL3.dll` and the MinGW runtime are on
`PATH`):

```sh
./build/bin/VenomCandle.exe
```

From PowerShell, add the runtime directory first:

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"
.\build\bin\VenomCandle.exe
```

## Configuration

`config/venomcandle.cfg` is an INI-style file. Every key is optional; missing
values keep built-in defaults. The file is copied next to the executable at build
time. Colours accept `#RRGGBB` or `#RRGGBBAA`. Timeframes accept `15s`, `5m`,
`4h`, `1d`, `1w`.

The demo feed is controlled by the `[demo]` section and can be disabled entirely;
the chart then simply waits for ticks submitted through the public API.

## Data API

```cpp
#include "charts/Chart.h"

vc::Chart chart(config.chart);

// Any producer thread may push ticks; no GPU work happens per tick.
chart.submitTick(vc::Tick{timestampNs, price, quantity});

std::vector<vc::Tick> batch = producer.poll();
chart.submitTicks(batch);

// Once per frame, on the render thread:
chart.processPendingData();

// Optional bulk history (for example from a database or file):
chart.loadHistoricalCandles(candles);
```

`Tick` contains only `timestamp` (nanoseconds since the Unix epoch, UTC),
`price` and `quantity`. Nothing in the pipeline assumes a symbol, broker or
transport.

## Architecture

```
src/
  core/       Application loop, configuration loading
  platform/   SDL3 window (RAII)
  graphics/   Vulkan context, swapchain, buffers, pipelines, frame loop, ImGui backend
  data/       Tick, Candle, Timeframe, CandleSeries, CandleBuilder,
              MarketDataProcessor (thread-safe ingress), SyntheticFeed (demo)
  charts/     Chart facade, ChartManager, ChartViewport (camera), layout, axis ticks
  renderers/  ChartRenderer, GridRenderer, candlesticks/CandlestickRenderer
  ui/         InputState, ChartInteraction, ChartOverlay (axes/labels/crosshair/HUD)
  utils/      math, formatting, platform-independent civil time
shaders/      GLSL sources, compiled to SPIR-V by glslc during the build
tests/        candle construction, timeframe, LOD, retention, viewport tests
```

Data flows in one direction:

```
feed -> Chart::submitTick(s) -> MarketDataProcessor (mutex-protected queue)
     -> (once per frame) CandleBuilder -> CandleSeries -> renderer upload
```

The renderer never allocates per frame. The candle instance buffer is uploaded
only when the visible range, LOD level, series revision or price scale changes;
horizontal panning and zooming only update push constants.

### Performance notes

- One instanced draw call renders the whole visible candle set. Each instance
  emits a procedural 12-vertex body + wick, so there is no per-candle geometry
  upload.
- `CandleSeries` stores base candles contiguously and materialises aggregation
  levels lazily (powers of two). Level tails are refreshed incrementally as live
  candles update, and levels are invalidated only when retention trims history.
- Instance data is normalised against the visible price range on the CPU, keeping
  full float precision even for instruments with large absolute prices.
- The grid is a fullscreen triangle; price/time line positions are computed in the
  fragment shader from uniforms, so panning never touches geometry buffers.
- The tick queue is drained once per frame; producers can push millions of ticks
  without triggering GPU work.

## Controls

- Mouse wheel: zoom time (Shift/Ctrl: zoom price)
- Wheel over the price axis: zoom price
- Wheel over the time axis: zoom time
- Left drag: pan time and price
- Drag the price axis: pan price
- Drag the time axis: pan time
- Double click: reset the view (price axis: re-enable auto scale)
- `R` or `Home`: reset the view
- Horizontal wheel: scroll time

## Tests

`venomcandle_tests` covers:

- timeframe parsing and bucket boundaries (including negative timestamps)
- OHLC/volume accumulation, exact candle boundaries, late-tick rejection
- invalid tick rejection and builder priming from existing history
- LOD aggregation correctness and incremental tail updates
- retention trimming behaviour
- chart pipeline (single/batch submission, historical replacement)
- viewport transforms, zoom anchoring and auto-scale range

```sh
ctest --test-dir build --output-on-failure
```
