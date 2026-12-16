#pragma once

#include "venom/scanner/market_data.h"
#include "venom/scanner/result.h"
#include "venom/scanner/types.h"

#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace vc::scanner {

struct OptionContract {
    InstrumentId id = kInvalidInstrument;
    InstrumentId underlying = kInvalidInstrument;
    TimestampNs expiry = kNoTimestamp;
    double strike = kNaN;
    OptionRight right = OptionRight::Unknown;

    double iv = kNaN;
    double delta = kNaN;
    double gamma = kNaN;
    double theta = kNaN;
    double vega = kNaN;
    double rho = kNaN;

    double openInterest = kNaN;
    double prevOpenInterest = kNaN;
    double volume = kNaN;
    double bid = kNaN;
    double ask = kNaN;
    double ltp = kNaN;

    // 52-week IV range supplied by the host. Used for IV rank/percentile.
    double iv52Low = kNaN;
    double iv52High = kNaN;
    std::vector<double> ivHistory;

    TimestampNs timestamp = kNoTimestamp;
};

struct OptionChainStats {
    InstrumentId underlying = kInvalidInstrument;
    double spot = kNaN;
    double pcrOi = kNaN;
    double pcrVolume = kNaN;
    double totalCallOi = kNaN;
    double totalPutOi = kNaN;
    double totalCallVolume = kNaN;
    double totalPutVolume = kNaN;
    double callWall = kNaN;
    double putWall = kNaN;
    double maxPain = kNaN;
    double gex = kNaN;
    double dex = kNaN;
    double vex = kNaN;
    double charm = kNaN;
    double atmIv = kNaN;
    double ivRank = kNaN;
    double ivPercentile = kNaN;
    double skew = kNaN;
    double termStructure = kNaN;
    double straddle = kNaN;
    double expectedMove = kNaN;
    double unusualVolume = kNaN;
    double flowImbalance = kNaN;
    TimestampNs timestamp = kNoTimestamp;
};

enum class OptionField : std::uint16_t {
    Strike = 0,
    Expiry,
    DaysToExpiry,
    IsCall,
    IsPut,
    Iv,
    Delta,
    Gamma,
    Theta,
    Vega,
    Rho,
    Intrinsic,
    Extrinsic,
    Moneyness,
    Oi,
    PrevOi,
    OiChange,
    OiChangePct,
    OptionVolume,
    Bid,
    Ask,
    Pcr,
    PcrVolume,
    CallWall,
    PutWall,
    Gex,
    Dex,
    Vex,
    Charm,
    IvRank,
    IvPercentile,
    Skew,
    TermStructure,
    Straddle,
    ExpectedMove,
    MaxPain,
    UnusualVolume,
    FlowImbalance
};

// Options data supplied by the host. Chain analytics are computed only from
// supplied contracts; no exchange or broker connection is made.
class OptionsData {
public:
    OptionsData() = default;

    void addContract(OptionContract contract);
    void rebuildChainStats(const MarketDataStore& market);
    void setChainStats(OptionChainStats stats);

    [[nodiscard]] std::size_t size() const noexcept { return m_contracts.size(); }
    [[nodiscard]] std::span<const OptionContract> contracts() const noexcept { return m_contracts; }
    [[nodiscard]] const OptionContract* contract(InstrumentId id) const noexcept;
    [[nodiscard]] std::span<const InstrumentId> underlyingContracts(InstrumentId underlying) const noexcept;
    [[nodiscard]] const OptionChainStats* chainStats(InstrumentId underlying) const noexcept;

    [[nodiscard]] Value value(InstrumentId id, OptionField field, TimestampNs asOf) const;

private:
    std::vector<OptionContract> m_contracts;
    std::unordered_map<InstrumentId, std::size_t> m_byId;
    std::unordered_map<InstrumentId, std::vector<InstrumentId>> m_byUnderlying;
    std::unordered_map<InstrumentId, OptionChainStats> m_chainStats;
};

} // namespace vc::scanner
