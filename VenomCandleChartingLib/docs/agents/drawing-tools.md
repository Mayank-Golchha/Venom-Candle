# Agent guide: chart drawing tools

This guide is a focused map for changing `src/tools` without needing to trace
the full app first. Read `docs/drawing-tools.md` for the public add-a-tool
checklist and this file for implementation details.

## Ownership and frame flow

- `Tool.h` defines `ToolDescriptor`, pointer coordinates, `ChartTool`, persistent
  `Drawing` objects, and the drawing document.
- `ToolManager.{h,cpp}` owns tool registration, activation, selection, defaults,
  pointer routing, snap/lock toggles, and drawing lifetime.
- `builtin/BuiltinTools.cpp` is the single built-in registry. Keep IDs stable:
  toolbar selection and persisted integrations refer to them.
- `builtin/<ToolName>Tool.cpp` owns one interaction state machine. Do not put
  toolbar widgets or rendering-window code in a tool implementation.
- `DrawingPrimitives.{h,cpp}` contains reusable persisted mark geometry.
- `ChartToolBar.{h,cpp}` renders descriptor roots and children. A nonempty
  `parentId` creates a submenu entry; `section` adds an in-menu heading.
- `ChartToolIcons.{h,cpp}` owns icon markup and native ImGui painters.
- `Application.cpp` passes one frame of input to the manager before chart
  interaction, then draws persisted marks/previews with the chart overlays.

## Coordinate and style rules

`ToolPointer::screen` is framebuffer pixel space. `ToolPointer::chart` stores a
fractional candle index and price. Use `ChartViewport` for both conversions;
do not calculate a second chart transform. Tools should start only when
`insidePlot` is true. Captured pointer releases are clamped to the plot area.

Persistent drawings inherit their creation tool's color and width from
`DrawingDocument::add`. Keep draw methods const and keep expensive calculations
out of per-frame drawing when their inputs can be cached at creation. Marks are
clipped to the main plot by the manager.

The manager returns to Cursor automatically when a non-sticky tool adds a
drawing. `ToolDescriptor::sticky` opts out for repeat-use tools such as Eraser;
`completeOnClick` is for one-shot actions such as Magnifier which do not add a
drawing. `TwoPointGesture` supports click-click and drag-release. The manager
suppresses chart interaction through the completion click so it cannot begin a
chart pan.

Selection is intentionally separate from tool interaction: choose Cursor, then
click a visible drawing. The style bar updates selected drawing style; with no
selection it changes the active tool's defaults. Fibonacci level visibility
and colors belong to `FibonacciDrawing` because those are per-level properties.

## Adding or changing a tool

1. Register a unique icon ID in `ChartToolIcons.cpp`; add both SVG markup and a
   native branch in `drawIcon`, unless a custom painter is registered.
2. Add a descriptor and factory in `BuiltinTools.cpp`. Register submenu parents
   before children. A tool with children stays a root descriptor.
3. Implement the interaction in its own `builtin/*Tool.cpp`. Use clicks for
   two-anchor lines, or pointer down/move/up for drag tools. Reset temporary
   state in `cancel()`.
4. Add a `Drawing` primitive if the mark persists. Implement both `draw` and
   `hitDistance` so the mark renders and can be selected/erased.
5. Add the source file to the `VenomCandle` executable list in `CMakeLists.txt`.
6. Build the app after editing. Add focused tests only when requested by the
   change/task owner.

## Current built-in grouping

- Trend Line root: Horizontal Line, Ray, Extended Line, Vertical Line,
  Horizontal Ray, Cross Line, Info Line, Trend Angle.
- Fibonacci Retracement is a separate root tool using the horizontal-levels
  glyph. It has nine enabled-by-default ratios (0, 23.6, 38.2, 50, 61.8, 78.6,
  100, 127.2, 161.8 percent).
- Long/Short Position root: measurement and volume submenu items.

When extending this system, keep submenu contents in descriptors rather than
hard-coding them into the toolbar.
