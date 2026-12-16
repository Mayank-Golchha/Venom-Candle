# Pine Script C++ Runtime

A Pine Script v5/v6 front end (lexer, recursive-descent parser, typed AST) and a
bar-by-bar execution engine written in C++20. The grammar follows
[`pinescript.ebnf`](pinescript.ebnf).

## Layout

```
include/pine/     public headers
  diagnostics.hpp   source locations and diagnostic bags
  token.hpp         token types
  lexer.hpp         lexer API
  ast.hpp           AST structures (Expr, Stmt, Program)
  parser.hpp        parser API
  value.hpp         runtime values (na, bool, number, string, color, array, object)
  typecheck.hpp     static type/qualifier checker
  compiler.hpp      lex + parse + validate entry point
  engine.hpp        bar-by-bar evaluator
  builtins.hpp      built-in function/constant dispatch
src/              implementations
tests/            self-contained test harness and five suites
tools/pine_run.cpp  pine-run command line tool
examples/demo.pine  sample script
```

## Build

```sh
cmake -S . -B build/cmake -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake -j 8
ctest --test-dir build/cmake --output-on-failure
```

Targets:

- `pine` - static library with the full pipeline
- `pine_lexer_tests`, `pine_parser_tests`, `pine_runtime_tests`, `pine_builtin_tests`,
  `pine_extended_tests`
- `pine-run` - run a `.pine` file against synthetic or CSV bars

## Language coverage

- `//@version=5|6` and other compiler annotations
- Numbers, strings, hex colors, comments, operators and 4-column indentation
  (INDENT/DEDENT tokens, parenthesised/bracket continuation, trailing-operator
  continuation)
- `export` declarations, contextual `type` / `method` / `enum` keywords
- Functions (inline `=>` and block bodies), default and named arguments,
  recursion, methods
- User-defined types with fields/defaults and `Type.new(...)` construction
- `var` / `varip` persistence, `once` blocks
- Assignments, compound assignments, tuple destructuring
- `if` / `else if` / `else` (statements and expressions), ternaries
- `for` (numeric and `for ... in`), tuple loops, `while`, `break`, `continue`
- `switch` with subject or boolean cases and a default branch
- Series history access (`close[1]`, `myVar[n]`, `(expr)[n]`)
- Namespaced calls (`ta.*`, `math.*`, `array.*`, `str.*`, `input.*`, ...)
- Built-in constants (`color.*`, `plot.style_*`, `shape.*`, `location.*`,
  `size.*`, `alert.freq_*`, `barstate.*`, `syminfo.*`, `timeframe.*`,
  `math.pi`, `barmerge.*`, `xloc.*`, `yloc.*`, `extend.*`, `position.*`, ...)
- Multi-timeframe `request.security(symbol, timeframe, expression, gaps, lookahead)`
  with OHLCV resampling for second/minute/hour/day/week/month timeframes,
  tuple expressions, gap suppression and lookahead mapping
- Static type and qualifier checking (`const` / `simple` / `series`, numeric
  and string types, `na`, `array<T>`, `map<K,V>`, tuples, enums and UDTs)
- Drawing objects: `label.*`, `line.*`, `box.*`, `table.*` and `linefill.*`,
  including `.new`, `.delete`, `.all`, setters/getters and method-call syntax
- Extended `ta.*` indicators: VWAP (anchored with optional bands), MACD,
  Bollinger Bands/width, Stochastic, CCI, DMI/ADX, Supertrend, SAR, ALMA, HMA,
  VWMA, SWMA, linear regression, correlation, pivots, cross helpers,
  highest/lowest bars, MFI, OBV, CMO, TSI, WPR, COG, Keltner channels and
  percentile interpolation

## Runtime semantics

The engine evaluates the AST once per bar. It tracks:

- per-variable history so `name[offset]` works for globals
- per-expression history so `(fast - slow)[1]` works
- per-call-site state so rolling built-ins (`ta.sma`, `ta.ema`, `ta.rsi`,
  `ta.atr`, `ta.crossover`, ...) keep their windows across bars
- function-local `var` state across calls and bars

Plot, alert and `hline`/`bgcolor` calls are recorded as structured records,
which makes the engine usable as a headless chart/alert backend. Drawing
objects created through `label.new`, `line.new`, `box.new`, `table.new` and
`linefill.new` are retained by the engine and exposed through
`labels()`, `lines()`, `boxes()`, `tables()` and `linefills()`. Runtime errors
are reported through the diagnostic bag and stop the run.

## CLI

```sh
build/cmake/pine-run examples/demo.pine --bars 200 --plots
build/cmake/pine-run examples/demo.pine --csv bars.csv \
    --symbol BTCUSD --timeframe 1D --input "Slow length=20"
```

Options include `--bars`, `--csv`, `--symbol`, `--timeframe`, `--input
KEY=VALUE`, `--dump`, `--plots`, `--drawings`, `--no-globals` and `--quiet`.
The CSV loader accepts `open,high,low,close,volume` or
`time,open,high,low,close,volume` rows and skips a header line.

## Remaining limitations

- `strategy.*` order/backtesting APIs are intentionally not implemented.
- `request.security` resamples the local bar series; fetching a different
  symbol from an external data source is out of scope.
- Venom Candle order-flow extensions expose `buy_volume`, `sell_volume`,
  `delta`, and `delta_percent` as bar series. A host adapter must populate
  these fields (for example, from classified trades or footprint rows) with
  `Bar::setOrderFlow()`; CSV input currently leaves them at zero.
- Drawing objects are stored as data only (no chart rendering layer).
- `map.*` is understood by the type checker; runtime map containers are not
  implemented.
