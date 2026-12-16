# Indicator search menu

The demo application's `fx` control lists registered indicators and adds a selected entry to the current chart. Built-in SMA, EMA, Bollinger Bands, VWAP, Volume, RSI, and MACD entries are registered by default.

## Time Profile

Add **Time Profile** from the indicator list. It builds TPO brackets from
candle high/low ranges for the latest selected daily session, weekly period,
or trailing composite session count. Bracket duration defaults to 30 minutes;
the default session is NSE regular hours (09:15–15:30 IST, UTC+05:30), and the
timezone, open/close, extended-hours handling, tick size, ticks per row, and
value-area percentage are configurable per symbol. POC, value area, a
configurable Initial Balance (two brackets by default), open/mid/last markers, single prints, and a volume
histogram can be toggled. Volume uses footprint price levels when available;
otherwise candle volume is distributed evenly through that candle's range.
TPOs use candle ranges, so they represent time-at-price brackets rather than
exchange-reported individual trade prints. Visible-range work is cached until
the candles, footprint data, viewport, or settings change.
The profile is anchored to the left edge: the earliest bracket starts on the
left, and later brackets extend to the right. It cannot be anchored on the
right.

The low/high TPO gradient is saved per symbol. **Remove symbol, keep color**
promotes the selected gradient to the default for symbols without an override
and removes only the current symbol's color override. These settings are stored
under `config/indicators/TimeProfile`.

## Liquidity Heatmap

Add **Liquidity Heatmap** from the indicator list. It records the current
bid/ask depth snapshot over elapsed time and displays liquidity as colored
time-by-price bands. The depth history begins when the overlay is added and
requires a data source that supplies market depth. Heatmap cells are enabled
by default; the depth profile, POC, wall lines, and pressure label are optional
overlays. The default price bin is 1.0 and can be adjusted for the instrument.
To bound memory, it retains up to 4,000 candle columns and 128 price bins per
candle, keeping bins closest to the candle's close.

Register a custom indicator before `Application::initialize()` so it appears in the same list:

```cpp
application.registerIndicator("Highest High Channel", vc::IndicatorKind::Overlay,
    [](vc::Chart& chart) {
        chart.addOverlay<MyHighestHighChannel>(20);
    });
```

Pane and annotation factories can use `createPane(...).addIndicator<T>(...)` and `addAnnotation<T>(...)` in the same callback. With a `Chart` directly, call `chart.indicatorRegistry().registerIndicator(...)` and add a selected item with `chart.addRegisteredIndicator(name)`. Register entries on the chart-owning thread.

## Option Greeks input

Supply timestamped values from any option data provider. The five fields
(`delta`, `gamma`, `theta`, `vega`, `rho`) are optional, so a provider can
send any subset. `setOptionGreeks()` replaces the history; `updateOptionGreeks()`
merges fields into the row at that timestamp and leaves omitted fields intact.
Rows are kept timestamp sorted, and updating a timestamp that is not present
creates it. The chart starts with an empty history.

```cpp
vc::OptionGreeks sample;
sample.timestamp = candleOpenTime;
sample.delta = 0.42;
sample.gamma = 0.08;
chart.updateOptionGreeks(sample); // theta, vega, rho remain unavailable
```

An indicator opts into recomputation when the Greeks revision changes and reads
the immutable snapshot in its compute overload:

```cpp
bool usesOptionGreeks() const noexcept override { return true; }

void computeAll(const vc::CandleSeries& candles,
                const vc::FootprintView& footprints,
                const vc::OptionGreeksView& greeks) override
{
    (void)footprints;
    for (std::size_t i = 0; i < candles.size(); ++i) {
        if (const auto* row = greeks.at(candles[i].openTime); row && row->delta) {
            // Use *row->delta to build indicator output for this candle.
        }
    }
}
```

Missing rows or fields return `nullptr` / an empty `std::optional`; consumers
should skip those values or apply their own fill policy. Snapshots remain valid
while indicator jobs run, including when the provider submits updates concurrently.
