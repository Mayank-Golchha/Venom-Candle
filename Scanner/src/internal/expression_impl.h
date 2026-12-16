#pragma once

#include "venom/scanner/expression.h"
#include "venom/scanner/fundamentals.h"
#include "venom/scanner/indicators.h"
#include "venom/scanner/market_data.h"
#include "venom/scanner/options.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vc::scanner {

enum class OpCode : std::uint8_t {
    PushConst = 0,
    PushMissing,
    LoadMarket,
    LoadFundamental,
    LoadOption,
    LoadIndicator,
    LoadCross,
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Pow,
    Neg,
    Not,
    CmpGt,
    CmpGe,
    CmpLt,
    CmpLe,
    CmpEq,
    CmpNe,
    CrossAbove,
    CrossBelow,
    JumpIfFalse,
    JumpIfTrue,
    Jump,
    JumpIfValidKeep,
    Pop,
    IsNull,
    IsValid,
    CallMath,
    Halt
};

enum class MathFunc : std::uint8_t {
    Abs = 0, Min, Max, Sqrt, Log, Log10, Exp, Pow, Floor, Ceil, Round, Sign,
    Clamp, SafeDiv, IsNull, IsValid, Coalesce, Between
};

enum class CrossKind : std::uint8_t { Rank = 0, Percentile, ZScore };

struct Instruction {
    OpCode op = OpCode::Halt;
    std::int32_t a = 0;
    std::int32_t b = 0;
};

struct IndicatorRequest {
    std::string name;
    std::vector<double> params;
    PriceSource source = PriceSource::Close;
    Timeframe timeframe = Timeframe::Day1;
    int offset = 0;
};

struct FundamentalRequest {
    std::string metric;
};

struct OptionRequest {
    OptionField field = OptionField::Strike;
};

struct ExpressionProgram;

struct CrossRequest {
    CrossKind kind = CrossKind::Rank;
    std::shared_ptr<const ExpressionProgram> operand;
};

struct ExpressionProgram {
    std::string text;
    std::vector<Instruction> instructions;
    std::vector<double> constants;
    std::vector<IndicatorRequest> indicators;
    std::vector<FundamentalRequest> fundamentals;
    std::vector<OptionRequest> options;
    std::vector<CrossRequest> crosses;
    int maxStack = 0;
    bool hasCrossSectional = false;
};

struct PreparedData {
    // [slot][instrument]
    std::vector<std::vector<Value>> indicators;
    std::vector<std::vector<Value>> fundamentals;
    std::vector<std::vector<Value>> options;
    std::vector<std::vector<Value>> crossResults;
};

struct EvalContext {
    const MarketDataView* market = nullptr;
    const FundamentalStore* fundamentals = nullptr;
    const OptionsData* options = nullptr;
    const PreparedData* prepared = nullptr;
    TimestampNs asOf = kNoTimestamp;
};

[[nodiscard]] Value evaluateProgram(const ExpressionProgram& program,
                                    const EvalContext& context,
                                    InstrumentId instrument,
                                    std::vector<Value>& stack);

} // namespace vc::scanner
