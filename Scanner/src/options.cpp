#include "venom/scanner/options.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <unordered_map>

namespace vc::scanner {
namespace {

constexpr double kDayNs = 86'400'000'000'000.0;

double safeDiv(double a, double b, double scale = 1.0)
{
    if (!std::isfinite(a) || !std::isfinite(b) || b == 0.0) return kNaN;
    return a / b * scale;
}

double spotOf(const MarketDataStore& market, InstrumentId id)
{
    if (id == kInvalidInstrument || id >= market.size()) return kNaN;
    const auto& snap = market.snapshot(id);
    if (std::isfinite(snap.last)) return snap.last;
    if (std::isfinite(snap.close)) return snap.close;
    const auto daily = market.series(id, Timeframe::Day1);
    if (!daily.empty() && std::isfinite(daily.back().close)) return daily.back().close;
    return kNaN;
}

double signFor(const OptionContract& contract)
{
    if (contract.right == OptionRight::Put) return -1.0;
    return 1.0;
}

} // namespace

void OptionsData::addContract(OptionContract contract)
{
    auto it = m_byId.find(contract.id);
    if (it != m_byId.end()) {
        m_contracts[it->second] = std::move(contract);
        return;
    }
    const std::size_t index = m_contracts.size();
    m_byId[contract.id] = index;
    m_byUnderlying[contract.underlying].push_back(contract.id);
    m_contracts.push_back(std::move(contract));
}

const OptionContract* OptionsData::contract(InstrumentId id) const noexcept
{
    auto it = m_byId.find(id);
    return it == m_byId.end() ? nullptr : &m_contracts[it->second];
}

std::span<const InstrumentId> OptionsData::underlyingContracts(InstrumentId underlying) const noexcept
{
    auto it = m_byUnderlying.find(underlying);
    if (it == m_byUnderlying.end()) return {};
    return it->second;
}

const OptionChainStats* OptionsData::chainStats(InstrumentId underlying) const noexcept
{
    auto it = m_chainStats.find(underlying);
    return it == m_chainStats.end() ? nullptr : &it->second;
}

void OptionsData::setChainStats(OptionChainStats stats)
{
    m_chainStats[stats.underlying] = std::move(stats);
}

void OptionsData::rebuildChainStats(const MarketDataStore& market)
{
    m_chainStats.clear();
    for (const auto& [underlying, ids] : m_byUnderlying) {
        OptionChainStats stats;
        stats.underlying = underlying;
        stats.spot = spotOf(market, underlying);
        double callOi = 0.0, putOi = 0.0;
        double callVolume = 0.0, putVolume = 0.0;
        double gex = 0.0, dex = 0.0, vex = 0.0, charm = 0.0;
        TimestampNs timestamp = kNoTimestamp;
        double maxCallOi = -1.0, maxPutOi = -1.0;
        double maxVolume = 0.0;
        double volumeSum = 0.0;
        std::size_t volumeCount = 0;
        std::vector<double> strikes;
        std::unordered_map<double, double> callOiByStrike;
        std::unordered_map<double, double> putOiByStrike;

        for (InstrumentId id : ids) {
            const OptionContract* c = contract(id);
            if (!c) continue;
            timestamp = std::max(timestamp, c->timestamp);
            if (std::isfinite(c->openInterest)) {
                if (c->right == OptionRight::Call) {
                    callOi += c->openInterest;
                    callOiByStrike[c->strike] += c->openInterest;
                    if (c->openInterest > maxCallOi) {
                        maxCallOi = c->openInterest;
                        stats.callWall = c->strike;
                    }
                } else if (c->right == OptionRight::Put) {
                    putOi += c->openInterest;
                    putOiByStrike[c->strike] += c->openInterest;
                    if (c->openInterest > maxPutOi) {
                        maxPutOi = c->openInterest;
                        stats.putWall = c->strike;
                    }
                }
            }
            if (std::isfinite(c->volume)) {
                if (c->right == OptionRight::Call) callVolume += c->volume;
                else if (c->right == OptionRight::Put) putVolume += c->volume;
                volumeSum += c->volume;
                ++volumeCount;
                maxVolume = std::max(maxVolume, c->volume);
            }
            if (std::isfinite(c->strike) && std::find(strikes.begin(), strikes.end(), c->strike) == strikes.end()) {
                strikes.push_back(c->strike);
            }
            if (std::isfinite(stats.spot) && std::isfinite(c->gamma) && std::isfinite(c->openInterest)) {
                gex += signFor(*c) * c->gamma * c->openInterest * stats.spot * stats.spot * 0.01;
            }
            if (std::isfinite(stats.spot) && std::isfinite(c->delta) && std::isfinite(c->openInterest)) {
                dex += signFor(*c) * std::abs(c->delta) * c->openInterest * stats.spot * 100.0;
            }
            if (std::isfinite(c->vega) && std::isfinite(c->openInterest)) {
                vex += signFor(*c) * c->vega * c->openInterest * 100.0;
            }
            if (std::isfinite(c->theta) && std::isfinite(c->openInterest)) {
                charm += signFor(*c) * c->theta * c->openInterest * 100.0;
            }
        }

        std::sort(strikes.begin(), strikes.end());
        stats.totalCallOi = callOi;
        stats.totalPutOi = putOi;
        stats.totalCallVolume = callVolume;
        stats.totalPutVolume = putVolume;
        stats.pcrOi = safeDiv(putOi, callOi);
        stats.pcrVolume = safeDiv(putVolume, callVolume);
        stats.gex = gex;
        stats.dex = dex;
        stats.vex = vex;
        stats.charm = charm;
        stats.unusualVolume = volumeCount > 1 ? safeDiv(maxVolume, volumeSum / static_cast<double>(volumeCount)) : kNaN;
        stats.flowImbalance = safeDiv(callVolume - putVolume, callVolume + putVolume, 100.0);
        stats.timestamp = timestamp;

        if (!strikes.empty() && std::isfinite(stats.spot)) {
            auto atm = std::lower_bound(strikes.begin(), strikes.end(), stats.spot);
            if (atm == strikes.end()) --atm;
            if (atm != strikes.begin()) {
                auto previous = std::prev(atm);
                if (std::abs(*previous - stats.spot) < std::abs(*atm - stats.spot)) atm = previous;
            }
            const double atmStrike = *atm;
            double callLtp = kNaN, putLtp = kNaN;
            double callIv = kNaN, putIv = kNaN;
            for (InstrumentId id : ids) {
                const OptionContract* c = contract(id);
                if (!c || c->strike != atmStrike) continue;
                if (c->right == OptionRight::Call) {
                    callLtp = c->ltp;
                    callIv = c->iv;
                } else if (c->right == OptionRight::Put) {
                    putLtp = c->ltp;
                    putIv = c->iv;
                }
            }
            if (std::isfinite(callLtp) && std::isfinite(putLtp)) {
                stats.straddle = callLtp + putLtp;
                stats.expectedMove = stats.straddle;
            }
            if (std::isfinite(callIv) && std::isfinite(putIv)) stats.atmIv = (callIv + putIv) * 0.5;
            else if (std::isfinite(callIv)) stats.atmIv = callIv;
            else if (std::isfinite(putIv)) stats.atmIv = putIv;
        }

        // IV rank/percentile from the ATM contract's supplied 52-week range.
        for (InstrumentId id : ids) {
            const OptionContract* c = contract(id);
            if (!c || !std::isfinite(c->iv)) continue;
            if (std::isfinite(c->iv52Low) && std::isfinite(c->iv52High) && c->iv52High > c->iv52Low) {
                stats.ivRank = (c->iv - c->iv52Low) / (c->iv52High - c->iv52Low) * 100.0;
                stats.ivPercentile = stats.ivRank;
                break;            }
        }

        // Skew: 25-delta-like OTM put IV minus OTM call IV around 0.95/1.05 spot.
        if (std::isfinite(stats.spot)) {
            double putIv = kNaN, callIv = kNaN;
            for (InstrumentId id : ids) {
                const OptionContract* c = contract(id);
                if (!c || !std::isfinite(c->iv) || !std::isfinite(c->strike)) continue;
                if (c->right == OptionRight::Put && c->strike <= stats.spot * 0.97) {
                    if (!std::isfinite(putIv) || c->strike > stats.spot * 0.93) putIv = c->iv;
                } else if (c->right == OptionRight::Call && c->strike >= stats.spot * 1.03) {
                    if (!std::isfinite(callIv) || c->strike < stats.spot * 1.07) callIv = c->iv;
                }
            }
            if (std::isfinite(putIv) && std::isfinite(callIv)) stats.skew = putIv - callIv;
        }

        // Term structure: far ATM IV minus near ATM IV.
        if (std::isfinite(stats.spot)) {
            TimestampNs nearExpiry = 0, farExpiry = 0;
            double nearIv = kNaN, farIv = kNaN;
            for (InstrumentId id : ids) {
                const OptionContract* c = contract(id);
                if (!c || !std::isfinite(c->iv) || !std::isfinite(c->strike)) continue;
                if (std::abs(c->strike - stats.spot) > stats.spot * 0.02) continue;
                if (nearExpiry == 0 || c->expiry < nearExpiry) {
                    nearExpiry = c->expiry;
                    nearIv = c->iv;
                }
                if (c->expiry > farExpiry) {
                    farExpiry = c->expiry;
                    farIv = c->iv;
                }
            }
            if (std::isfinite(nearIv) && std::isfinite(farIv) && farExpiry != nearExpiry) {
                stats.termStructure = farIv - nearIv;
            }
        }

        // Max pain.
        if (!strikes.empty()) {
            double bestPain = std::numeric_limits<double>::infinity();
            double bestStrike = kNaN;
            for (double candidate : strikes) {
                double pain = 0.0;
                for (const auto& [strike, oi] : callOiByStrike) {
                    if (candidate > strike) pain += (candidate - strike) * oi;
                }
                for (const auto& [strike, oi] : putOiByStrike) {
                    if (candidate < strike) pain += (strike - candidate) * oi;
                }
                if (pain < bestPain) {
                    bestPain = pain;
                    bestStrike = candidate;
                }
            }
            stats.maxPain = bestStrike;
        }

        m_chainStats[underlying] = stats;
    }
}

Value OptionsData::value(InstrumentId id, OptionField field, TimestampNs asOf) const
{
    const OptionContract* c = contract(id);
    if (!c) return Value::missing();
    if (asOf != kNoTimestamp && c->timestamp != kNoTimestamp && c->timestamp > asOf) {
        return Value::missing();
    }
    const OptionChainStats* stats = chainStats(c->underlying);
    const double spot = stats ? stats->spot : kNaN;
    const TimestampNs reference = asOf != kNoTimestamp ? asOf : c->timestamp;

    auto chain = [&](double OptionChainStats::*member) -> Value {
        if (!stats) return Value::missing();
        const double value = stats->*member;
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    };
    auto contractValue = [&](double OptionContract::*member) -> Value {
        const double value = c->*member;
        return std::isfinite(value) ? Value::of(value) : Value::missing();
    };

    switch (field) {
    case OptionField::Strike: return contractValue(&OptionContract::strike);
    case OptionField::Expiry:
        return c->expiry != kNoTimestamp ? Value::of(static_cast<double>(c->expiry))
                                         : Value::missing();
    case OptionField::DaysToExpiry: {
        if (reference == kNoTimestamp || c->expiry == kNoTimestamp) return Value::missing();
        return Value::of(static_cast<double>(c->expiry - reference) / kDayNs);
    }
    case OptionField::IsCall: return Value::of(c->right == OptionRight::Call ? 1.0 : 0.0);
    case OptionField::IsPut: return Value::of(c->right == OptionRight::Put ? 1.0 : 0.0);
    case OptionField::Iv: return contractValue(&OptionContract::iv);
    case OptionField::Delta: return contractValue(&OptionContract::delta);
    case OptionField::Gamma: return contractValue(&OptionContract::gamma);
    case OptionField::Theta: return contractValue(&OptionContract::theta);
    case OptionField::Vega: return contractValue(&OptionContract::vega);
    case OptionField::Rho: return contractValue(&OptionContract::rho);
    case OptionField::Intrinsic: {
        if (!std::isfinite(spot) || !std::isfinite(c->strike)) return Value::missing();
        if (c->right == OptionRight::Call) return Value::of(std::max(0.0, spot - c->strike));
        if (c->right == OptionRight::Put) return Value::of(std::max(0.0, c->strike - spot));
        return Value::missing();
    }
    case OptionField::Extrinsic: {
        Value intrinsic = value(id, OptionField::Intrinsic, asOf);
        if (!intrinsic.valid || !std::isfinite(c->ltp)) return Value::missing();
        return Value::of(c->ltp - intrinsic.number);
    }
    case OptionField::Moneyness: {
        if (!std::isfinite(spot) || !std::isfinite(c->strike) || spot == 0.0) return Value::missing();
        return Value::of(c->strike / spot);
    }
    case OptionField::Oi: return contractValue(&OptionContract::openInterest);
    case OptionField::PrevOi: return contractValue(&OptionContract::prevOpenInterest);
    case OptionField::OiChange: {
        if (!std::isfinite(c->openInterest) || !std::isfinite(c->prevOpenInterest)) return Value::missing();
        return Value::of(c->openInterest - c->prevOpenInterest);
    }
    case OptionField::OiChangePct: {
        if (!std::isfinite(c->openInterest) || !std::isfinite(c->prevOpenInterest) ||
            c->prevOpenInterest == 0.0) return Value::missing();
        return Value::of((c->openInterest / c->prevOpenInterest - 1.0) * 100.0);
    }
    case OptionField::OptionVolume: return contractValue(&OptionContract::volume);
    case OptionField::Bid: return contractValue(&OptionContract::bid);
    case OptionField::Ask: return contractValue(&OptionContract::ask);
    case OptionField::Pcr: return chain(&OptionChainStats::pcrOi);
    case OptionField::PcrVolume: return chain(&OptionChainStats::pcrVolume);
    case OptionField::CallWall: return chain(&OptionChainStats::callWall);
    case OptionField::PutWall: return chain(&OptionChainStats::putWall);
    case OptionField::Gex: return chain(&OptionChainStats::gex);
    case OptionField::Dex: return chain(&OptionChainStats::dex);
    case OptionField::Vex: return chain(&OptionChainStats::vex);
    case OptionField::Charm: return chain(&OptionChainStats::charm);
    case OptionField::IvRank: {
        if (std::isfinite(c->iv) && std::isfinite(c->iv52Low) && std::isfinite(c->iv52High) &&
            c->iv52High > c->iv52Low) {
            return Value::of((c->iv - c->iv52Low) / (c->iv52High - c->iv52Low) * 100.0);
        }
        return chain(&OptionChainStats::ivRank);
    }
    case OptionField::IvPercentile: {
        if (std::isfinite(c->iv) && std::isfinite(c->iv52Low) && std::isfinite(c->iv52High) &&
            c->iv52High > c->iv52Low) {
            return Value::of((c->iv - c->iv52Low) / (c->iv52High - c->iv52Low) * 100.0);
        }
        return chain(&OptionChainStats::ivPercentile);
    }
    case OptionField::Skew: return chain(&OptionChainStats::skew);
    case OptionField::TermStructure: return chain(&OptionChainStats::termStructure);
    case OptionField::Straddle: return chain(&OptionChainStats::straddle);
    case OptionField::ExpectedMove: return chain(&OptionChainStats::expectedMove);
    case OptionField::MaxPain: return chain(&OptionChainStats::maxPain);
    case OptionField::UnusualVolume: return chain(&OptionChainStats::unusualVolume);
    case OptionField::FlowImbalance: return chain(&OptionChainStats::flowImbalance);
    }
    return Value::missing();
}

} // namespace vc::scanner
