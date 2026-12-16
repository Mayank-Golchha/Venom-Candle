#pragma once

#include "venom/scanner/indicators.h"

#include <cstdint>

namespace vc::scanner::detail {

enum class BuiltinId : std::uint16_t {
    Sma = 0, Ema, Wma, Vwma, Hma, Dema, Tema, Kama, Zlema, Smma,
    Rsi, Macd, Stoch, StochRsi, Cci, Roc, Momentum, WilliamsR, Adx,
    Aroon, Ultimate, Trix,
    Atr, AtrPct, Bollinger, Keltner, Donchian, HistVol, RealizedVol, Stddev,
    Squeeze, Parkinson, GarmanKlass, RogersSatchell,
    Obv, Cmf, Mfi, Ad, ForceIndex, VolumeOsc, RelVolume, Vwap, AnchoredVwap,
    VolumeProfile,
    EngulfingBull, EngulfingBear, Doji, Hammer, ShootingStar, MorningStar,
    EveningStar, InsideBar, OutsideBar, PinBar, HigherHigh, HigherLow,
    LowerHigh, LowerLow, SwingHigh, SwingLow, Breakout, Breakdown, Support,
    Resistance, ConsecutiveBull, ConsecutiveBear, LargeCandle, ReversalCandle,
    PriceCompression, PriceExpansion, GapUp, GapDown,
    Highest, Lowest, Sum, Avg, Change, PctChange, Slope
};

void registerBuiltinIndicators(IndicatorRegistry& registry);
void computeBuiltin(BuiltinId id, int variant, const IndicatorInput& input,
                    std::vector<double>& out);

} // namespace vc::scanner::detail
