# Tick-driven indicators

Pane and overlay indicators can consume each classified live trade without
copying the tick history. Override `usesTicks()` and `onTicks()`:

```cpp
class MyTickPane : public PaneIndicator {
public:
    bool usesTicks() const noexcept override { return true; }

protected:
    void onTicks(const CandleSeries& bars, std::span<const Tick> ticks) override {
        for (const Tick& tick : ticks) {
            if (tick.side == TradeSide::Buy) buyVolume += tick.quantity;
            if (tick.side == TradeSide::Sell) sellVolume += tick.quantity;
        }
        // Update your retained indicator state from this batch.
        (void)bars;
    }
};
```

The chart queues ticks only while at least one pane or overlay opts in. At the
next indicator update it transfers the queued vector into an immutable
`TickView` and shares that batch among workers. `onTicks()` runs once per
delivered batch on the indicator worker. Its state belongs to that indicator
instance; keep it thread-confined and write render output to the usual pending
lines, bands, or bars. An indicator can override `computeTickUpdate()` to
refresh output after a tick-only change without rebuilding candle history.

Tick batches start when the indicator is attached. The API does not retain or
replay the full historical tick stream. Use `computeAll()` with candles or
other retained historical data to seed state, then process ticks incrementally.
Unknown trade sides should be ignored or handled explicitly by the indicator.

Split CVD uses historical footprint totals to seed its chart bars. It then
applies every delivered classified buy/sell tick to the current bar and keeps
one cumulative point per bar, rather than storing all trades.
