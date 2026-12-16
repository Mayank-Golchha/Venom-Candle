# Desktop Host Bridge design

## Goal and ownership

`VenomCandleServer.exe` remains the public REST/WebSocket server. A running
VenomCandle desktop instance can optionally register as an engine host over a
separate local IPC channel. The desktop remains the sole owner of its charts,
drawings, indicators, SDL/Vulkan resources, and rendering loop. The server keeps
no pointers to desktop objects and does not create a second chart engine.

The bridge is optional. The server continues to serve transport operations,
capability discovery, and Pine script operations. On Windows, the first chart
creation request launches the standalone chart host if needed. Other
host-dependent requests return `host_unavailable` when no host is connected.

## IPC choice

Use Windows named pipes for the first Windows implementation:

```text
\\.\pipe\VenomCandle.EngineHost.v1
```

The server creates the pipe and accepts a local desktop host connection. Remote
clients are rejected, and Windows applies the server process's default pipe
security descriptor. The desktop connects from a background IPC worker after
its normal startup; pipe connection failure does not fail desktop startup. On
the first `chart.create`, the server can launch the adjacent standalone
`VenomCandle.exe` in offline engine-host mode, so no broker login or manual app
launch is needed. That mode leaves market data detached; the request supplies
the chart's historical candles. A Unix-domain socket can implement the same
internal transport interface on other platforms later.

IPC uses a 4-byte little-endian payload length followed by one UTF-8 JSON
message. The maximum message size is 1 MiB. Framing, connection lifecycle,
timeouts, and request correlation belong to the IPC transport, not the public
REST/WebSocket protocol. No SDK is required to use either interface.

## Internal protocol

The IPC schema has its own protocol name and version. It does not reuse public
RPC envelopes or public method names. Initial message kinds:

```json
{"protocol":"venomcandle.engine-host","version":1,"kind":"register",
 "instance_id":"desktop-7f...","pid":1234,"app_version":"0.1.0",
 "capabilities":["chart.create","chart.state","drawing.create","drawing.list","drawing.find","drawing.delete"]}
```

The server replies with an assigned `host_id`, accepted capabilities, and
protocol limits. A command is a host-scoped message with its own correlation ID:

```json
{"protocol":"venomcandle.engine-host","version":1,"kind":"command",
 "host_id":"host-1","correlation_id":"op-42",
 "command":"chart.create","payload":{"symbol":"NIFTY","timeframe":"5m"}}
```

The host responds with the same correlation ID and either a typed result or a
structured error. The desktop may emit unsolicited events:

```json
{"protocol":"venomcandle.engine-host","version":1,"kind":"event",
 "host_id":"host-1","event":"chart.state_changed",
 "payload":{"chart_id":"chart-1","revision":18}}
```

The server maps public operations to internal host commands in an adapter. This
keeps public API naming and compatibility independent from IPC framing and
host implementation details.

## Routing and failure behavior

- The server tracks connected hosts, advertised capabilities, and pending
  correlation IDs.
- A public request may select a `host_id`. With one suitable host, it can be
  selected by default; with multiple suitable hosts, the caller must select
  one.
- A method is forwarded only when the host advertised that capability.
- Each forwarded request has a deadline. Timeout, disconnect, unsupported
  capability, and malformed host response have distinct structured errors.
- Disconnect removes the host and fails its pending requests. Reconnection
  creates a fresh session; chart IDs remain scoped to the host instance.
- The server relays host events to subscribed public WebSocket sessions using
  bounded per-client queues. Slow clients are disconnected or have only
  explicitly coalescible state events dropped; broker callbacks never write to
  a socket.

## Desktop thread boundary

The IPC worker must never mutate `Chart`, `ChartManager`, `ToolManager`, ImGui,
or Vulkan state. It validates and decodes requests into value-only commands,
then pushes them to a bounded queue. The existing application/render thread
drains the queue between frames and performs operations through the existing
chart, layout, indicator, and drawing systems. Results and event snapshots go
to a separate bounded outbound queue consumed by the IPC worker.

This keeps all UI and rendering operations on the thread that already owns
them. Closing the pipe cancels queued work where possible and releases all
host-session state without affecting normal desktop interaction.

## Engine integration mapping

| Public API family | Desktop-side owner |
| --- | --- |
| Chart create/close/state/layout | `Application`, `ChartManager`, `LayoutManager`, renderers |
| Drawing CRUD and visibility/lock | `ToolManager`, per-chart `DrawingDocument`, chart coordinate transforms |
| Indicator registry and instances | `Chart::indicatorRegistry`, overlays, panes, existing factories |
| Chart/indicator events | Snapshots produced on the render thread and relayed by the server |
| Historical/live market data | Existing provider adapters and chart market-data pipeline; ownership must be explicit before forwarding |

Chart creation must go through the same application path that creates a layout
panel and lazily creates its renderer. Calling `ChartManager::createChart`
alone is insufficient to make a visible chart. Drawing requests use candle
index/price coordinates and are stored on the desktop side. Indicator
calculations remain in existing indicator classes and the Pine runtime.

## Staged implementation plan

1. Add drawings, built-in indicator configuration, and events incrementally;
   advertise each only after desktop-side integration and tests pass.
2. Integrate broker data-source operations separately after provider ownership
   and credential boundaries are defined.

## Implemented first slice

The Windows named-pipe transport and optional desktop host are now implemented
with overlapped I/O so commands can be sent while the host is waiting for them.
The desktop advertises chart create/close/list/state, symbol/timeframe/type selection, toolbar/menu visibility, drawing create/list/find/delete, data source discovery/demo selection, and live tick subscribe/unsubscribe.
Commands are queued by the IPC worker
and executed on the application frame thread. Chart creation uses the
application's chart manager, layout, and renderer. A supplied `bars` array is
loaded into the chart without attaching a broker or market-data source. The
server can launch the adjacent standalone app in offline host mode. Drawing
records are owned by per-chart drawing documents, with generated IDs scoped to
their chart. The optional demo source is synthetic and explicitly selected. Tick callbacks queue chart updates for the application thread and emit host events that the API relays to the WebSocket session owning the subscription. Unsupported commands are rejected and are not included in host capabilities. Indicator CRUD/configuration and historical data loading remain staged work.
