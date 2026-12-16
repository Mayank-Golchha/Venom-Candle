# Drawing tools

The chart drawing tools live in `src/tools`. Each interaction is a small
`ChartTool` implementation and each persistent chart mark is a `Drawing`.
`ToolManager` owns activation, pointer events, snapping, lock state, and the
drawing document. `ChartToolBar` renders the registry and does not own tool
behavior.

## Add a tool

1. Add an icon through `vc::icons::registerIcon`. Provide its SVG markup and an
   `IconPainter` callback for the current ImGui renderer.
2. Implement a `ChartTool` in its own file and expose a factory returning a
   `std::unique_ptr<ChartTool>`.
3. Register its descriptor and factory in `registerBuiltinTools` and list the
   new source file in CMake.

The toolbar uses the descriptor's `id`, `label`, and `iconId`. Set an existing
tool's id as `parentId` to place the item inside its arrow submenu. Set `section`
to add a heading and group entries in that submenu. Root items appear in toolbar
registration order. Drawing implementations receive chart coordinates through
`ToolPointer::chart`; use `DrawingDocument` to persist marks that should render
after the interaction ends.

Example descriptor for a child item:

```cpp
manager.registerTool(
    {"my-measurement", "My Measurement", "my-measurement-icon",
     "measurements", "MEASUREMENTS", vc::tools::ToolRole::Drawing},
    vc::tools::createMyMeasurementTool);
```

Register the parent before its child. The manager rejects unknown parents,
duplicate ids, missing icons, and empty factories.

Select a drawing with the Cursor tool to open its compact style bar. Palette
buttons and width choices update that drawing. When a drawing tool is active,
the same controls set defaults for the next drawing. Fibonacci Retracement
also has a settings popup for enabling levels and changing each level color.

For a short, agent-oriented map of the source files and invariants, read
[`docs/agents/drawing-tools.md`](agents/drawing-tools.md).

## Tool lifecycle

Non-sticky drawing tools return to Cursor as soon as they commit a mark. One
click tools (horizontal or vertical line, flag, text) finish on the first click;
two anchor tools (Fibonacci, trend lines, volume profile) finish on the second
anchor. Set `sticky = true` for repeat-use tools such as Eraser. One-shot actions
that do not create a Drawing can set `completeOnClick = true` (Magnifier). Right
click cancels an unfinished drawing and returns to Cursor. Two anchor tools can
share `builtin/TwoPointGesture.h`, which accepts click-click and drag-release.

Volume Profile approximates volume-at-price from OHLCV candles: it distributes
each candle's volume uniformly over its high/low interval, split by candle
direction. It marks the point of control and 70% value area. The feed has no
exchange volume-at-price data, so this remains an estimate.

Fixed Range Time Profile uses the same two-anchor interaction. It uses the Time
Profile overlay's session, bracket, tick grouping, footprint volume, and display
settings to build TPO rows for the selected candle range.
