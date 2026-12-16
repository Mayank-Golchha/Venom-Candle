# VenomCandle Engine API — communication layer

This optional standalone process provides the first version of the public
communication boundary. It is deliberately separate from the desktop target
and does not embed the chart UI, load broker credentials, or add SDKs.

## Transport and contract

- HTTP REST for request/response calls.
- WebSocket for a persistent, bidirectional session and live tick events.
- JSON envelopes with API major version `1`; transport implementations share
  the same method names and structured error shape.
- The server binds to `127.0.0.1` only. Remote access and authentication are
  intentionally unavailable until an authenticated deployment model exists.

Transport methods are `system.ping` and `system.capabilities`. The server also
connects to the existing Pine-inspired C++ runtime for script registration,
compilation, and bounded execution over caller-supplied OHLCV bars. On Windows,
a running desktop can register over the internal named-pipe bridge. The current
desktop host implements chart create/close/list/state, symbol/timeframe/type
selection, toolbar/menu visibility, and drawing create/list/find/delete using
the existing drawing document and renderer. On Windows, the first
`chart.create` request can launch the adjacent standalone `VenomCandle.exe`
automatically; it runs without broker login. A `bars` array can supply
historical OHLCV data directly. The host also supports an explicitly synthetic
demo source and live tick subscriptions over WebSocket.

### REST routes

| Method | Path | Purpose |
| --- | --- | --- |
| `GET` | `/health` | Process health |
| `GET` | `/api/v1/capabilities` | Version, transports, and implemented methods |
| `POST` | `/api/v1/rpc` | Versioned method request |
| `GET` + WebSocket upgrade | `/api/v1/stream` | Persistent request/event channel |

RPC request:

```json
{"version":"1","id":"req-1","method":"system.ping","params":{}}
```

Success response:

```json
{"id":"req-1","result":{"status":"ok"}}
```

Error response:

```json
{"id":"req-1","error":{"code":"method_not_found","message":"No such API method: chart.create"}}
```

### Create a chart from supplied data

`chart.create` accepts 1 to 2,000 ascending OHLCV records. Bar `time` values
are Unix epoch seconds. If the standalone desktop executable is beside the
server, Windows starts it automatically on the first chart request.

```json
{"version":"1","id":"chart-1","method":"chart.create","params":{"symbol":"DEMO","timeframe":"1m","chart_type":"candlestick","bars":[{"time":1735689600,"open":100,"high":102,"low":99,"close":101,"volume":500},{"time":1735689660,"open":101,"high":104,"low":100,"close":103,"volume":650}]}}
```

The response includes `chart_id` and `candle_count`.

### Drawing operations

Drawing methods use the chart's existing drawing document and return stable
`drawing_id` values scoped to their `chart_id`. Drawing coordinates use a
zero-based candle index for `x` and price for `y`. Supported types are
`trend-line`, `ray`, `extended-line`, `horizontal-line`, `horizontal-ray`,
`vertical-line`, `rectangle`, `fibonacci`, and `text`. Optional `color` accepts
`#RRGGBB` or `#RRGGBBAA`; `width` accepts 0.5 through 6.

```json
{"version":"1","id":"draw-1","method":"drawing.create","params":{"chart_id":"main","type":"trend-line","x1":4,"y1":101.5,"x2":18,"y2":106.25,"color":"#36A2EB","width":2}}
```

`drawing.list` returns drawings with type, lock state, normalized RGBA color,
width, and geometry. It supports an optional exact `type` filter and
`offset`/`limit` pagination (the limit is at most 500). `drawing.find` retrieves
one drawing by ID, and `drawing.delete` removes it from that chart. The
examples use `main`, the first chart ID created by the standalone host.

```json
{"version":"1","id":"draw-list","method":"drawing.list","params":{"chart_id":"main","type":"trend-line","offset":0,"limit":100}}
```

```json
{"version":"1","id":"draw-get","method":"drawing.find","params":{"chart_id":"main","drawing_id":"drawing-1"}}
```

```json
{"version":"1","id":"draw-delete","method":"drawing.delete","params":{"chart_id":"main","drawing_id":"drawing-1"}}
```

### Pine script operations

`indicator.register_script` compiles and stores a named source in the running
server process, returning a server-generated `script_id`. Up to 128 scripts can
be registered at once. `indicator.remove_script` removes a script by ID.

```json
{"version":"1","id":"register-1","method":"indicator.register_script","params":{"name":"My EMA","source":"plot(ta.ema(close, 20))"}}
```

```json
{"version":"1","id":"remove-1","method":"indicator.remove_script","params":{"script_id":"script-1"}}
```

`indicator.compile_script` accepts a `source` string and returns compiler
diagnostics without executing the script:

```json
{"version":"1","id":"compile-1","method":"indicator.compile_script","params":{"source":"plot(ta.ema(close, 20))"}}
```

`indicator.execute_script` accepts either a source string or a registered
`script_id`, plus real bars supplied by the caller. Timestamps are Unix epoch
seconds, in ascending bar order. Source is limited to 256 KiB and execution
accepts at most 2,000 bars; the existing Pine engine also receives loop and
call-depth limits. The current limits are returned by
`system.capabilities.limits`.

```json
{"version":"1","id":"run-1","method":"indicator.execute_script","params":{"symbol":"NIFTY","timeframe":"5","source":"plot(ta.ema(close, 2), title=\"EMA\")","bars":[{"time":1735689600,"open":100,"high":102,"low":99,"close":101,"volume":10},{"time":1735689900,"open":101,"high":104,"low":100,"close":103,"volume":15}]}}
```

The result contains the processed bar count, plot records and alert records.
`na` and non-finite Pine values serialize as JSON `null`.

WebSocket peers receive a `connection.ready` event after connecting. They can
send the same RPC request envelopes and receive the same response envelopes.
`market.subscribe_ticks` is accepted on this WebSocket only. After its response,
matching ticks arrive as `market.tick` events; `market.unsubscribe_ticks` ends
the subscription. Event payload fields are at the top level alongside `event`,
including a nested `tick` object. Closing the WebSocket cleans up subscriptions.

### Data sources and live ticks

`datasource.list` reports whether the host has an active source. For an offline
chart, `datasource.use_demo` explicitly selects the built-in synthetic feed; it
is generated demo data, not broker data. The demo source cannot replace an
already active real source. `market.subscribe_ticks` requires an existing chart
whose active symbol matches the requested symbol. Each tick updates that chart
and is delivered to the subscribing WebSocket. HTTP requests cannot receive
live tick events.

The repository-root `main.py` demonstrates creating a dummy-data chart, adding
a trend line, running a Pine EMA calculation, selecting the demo feed when
needed, and printing ticks. Start `VenomCandleServer.exe` first, then run
`python main.py`.

## Build

The server is opt-in so the existing desktop application does not acquire new
dependencies or change behavior:

```sh
cmake -S . -B build/api -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 \
  -DVENOMCANDLE_BUILD_ENGINE_API=ON
cmake --build build/api --target VenomCandleServer
```

The API target requires Boost 1.80 or newer with the `json` and `system`
components. It links the existing `pine` target for Pine execution. The
existing charting target remains buildable with the option off.

## Run

```sh
./build/api/bin/VenomCandleServer.exe --port 8765
```

The server stops with Ctrl+C. Example request:

```sh
curl http://127.0.0.1:8765/api/v1/capabilities
curl -H "Content-Type: application/json" \
  -d '{"version":"1","id":"req-1","method":"system.ping","params":{}}' \
  http://127.0.0.1:8765/api/v1/rpc
```

## Remaining boundary

The desktop `Application` owns the SDL window, Vulkan renderers, chart manager,
layout, and drawing `ToolManager`. Those objects live in the desktop process;
the standalone server never stores or renders chart objects itself. The
implemented bridge forwards chart and drawing operations and live tick
subscriptions to that host. Tick callbacks enqueue bounded events and chart
updates for the application frame thread; they never write directly to network
sockets. Built-in indicator CRUD/configuration and historical data loading
remain future API capabilities.

The IPC framing, thread boundary, and remaining integration work are documented
in [DESKTOP_HOST_BRIDGE.md](DESKTOP_HOST_BRIDGE.md).
