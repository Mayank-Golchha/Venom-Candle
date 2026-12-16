#include "indicators/builtin/overlay/InstitutionalLevels.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <map>
#include <limits>
#include <set>
#include <string>

#include "data/CandleSeries.h"
#include "data/MarketDataEngine.h"
#include <imgui.h>

namespace vc {
namespace {
constexpr std::array<const char*, 16> kNames{
    "Top Buy Imbalance", "Top Sell Imbalance", "Aggressive Buying Level",
    "Aggressive Selling Level", "Biggest Buy Execution", "Biggest Sell Execution",
    "Buy Absorption Level", "Sell Absorption Level", "Maximum Positive Delta",
    "Maximum Negative Delta", "Session POC", "Delta Flip Level", "Temporal Delta Flip",
    "Trapped Buyers Level", "Trapped Sellers Level", "Liquidity Sweep Level"};
struct Bucket {
    std::int64_t price = 0;
    double buy = 0, sell = 0, unknown = 0, largestBuy = 0, largestSell = 0;
    double largestBuyPrice = 0, largestSellPrice = 0;
    TimestampNs largestBuyTime = 0, largestSellTime = 0;
    std::size_t count = 0;
    std::size_t largeTradeCount = 0;
    [[nodiscard]] double total() const { return buy + sell + unknown; }
    [[nodiscard]] double delta() const { return buy - sell; }
};
using Choice = std::optional<std::int64_t>;
}

InstitutionalLevels::InstitutionalLevels()
{
    m_show.fill(true);
    const std::array<Color, LevelCount> defaults{{
        {0.20f,.82f,.42f,1}, {.92f,.24f,.28f,1}, {0.15f,.75f,.34f,1},
        {.88f,.20f,.23f,1}, {.10f,.95f,.55f,1}, {1,.25f,.30f,1},
        {.12f,.72f,.55f,1}, {.78f,.25f,.48f,1}, {.2f,.9f,.35f,1},
        {.95f,.25f,.30f,1}, {.95f,.75f,.18f,1}, {.25f,.72f,.95f,1},
        {.7f,.35f,.9f,1}, {.25f,.85f,.85f,1}, {.95f,.45f,.2f,1}, {.3f,.75f,.95f,1}}};
    m_colors = defaults;
    for (std::size_t i = 0; i < LevelCount; ++i) {
        addBoolParam(std::string("Show: ") + kNames[i], &m_show[i]);
        addColorParam(std::string(kNames[i]) + " color", &m_colors[i]);
    }
    addIntParam("Session (0=current, 1=previous, 2=historical)", &m_sessionChoice, 0, 2);
    addIntParam("Historical session offset", &m_sessionsBack, 2, 60);
    addIntParam("Session timezone offset (minutes)", &m_sessionTimezoneMinutes, -720, 840);
    addIntParam("Session open (minute of day)", &m_sessionOpenMinute, 0, 1439);
    addIntParam("Session close (minute of day)", &m_sessionCloseMinute, 1, 1440);
    addDoubleParam("Instrument tick size", &m_tickSize, 0.000001, 100000.0, "%.6f");
    addFloatParam("Imbalance ratio", &m_imbalanceRatio, 1.01f, 20.0f, "%.2f");
    addIntParam("Minimum level volume", &m_minimumVolume, 0, 100000000);
    addIntParam("Large trade threshold", &m_largeTradeThreshold, 1, 100000000);
    addIntParam("Minimum imbalance stack", &m_minimumStack, 2, 30);
    addIntParam("Observation window (trades)", &m_observationTrades, 2, 5000);
    addIntParam("Adverse move to confirm (ticks)", &m_adverseTicks, 1, 100);
    addIntParam("Minimum evidence score", &m_minimumEvidence, 1, 10);
}

void InstitutionalLevels::invalidate() noexcept
{
    OverlayIndicator::invalidate();
}

void InstitutionalLevels::setActiveSymbol(std::string_view symbol)
{
    if (m_activeSymbol == symbol) return;
    m_activeSymbol.assign(symbol);
    m_ticks.clear();
    m_classifier.reset();
    invalidate();
}

bool InstitutionalLevels::drawSettingsUi()
{
    ImGui::BeginChild("##institutional_levels_settings_scroll", {0.0f, 250.0f}, false,
                      ImGuiWindowFlags_AlwaysVerticalScrollbar);
    const bool changed = OverlayIndicator::drawSettingsUi();
    ImGui::EndChild();
    return changed;
}

void InstitutionalLevels::onTicks(const CandleSeries&, std::span<const Tick> ticks)
{
    for (const Tick& source : ticks) {
        Tick tick = source;
        const TradeSide inferredSide = m_classifier.classify(tick);
        if (tick.side == TradeSide::Unknown) tick.side = inferredSide;
        if (std::isfinite(tick.price) && tick.price > 0 && std::isfinite(tick.quantity) && tick.quantity >= 0)
            m_ticks.push_back(tick);
    }
    if (m_ticks.size() > 5'000'000) m_ticks.erase(m_ticks.begin(), m_ticks.begin() + 1'000'000);
}

bool InstitutionalLevels::computeTickUpdate(const CandleSeries& series)
{
    calculate(series);
    return true;
}

void InstitutionalLevels::computeAll(const CandleSeries& series, const FootprintView&,
                                     const OptionGreeksView&, const MarketDepthView&)
{
    calculate(series);
}

void InstitutionalLevels::calculate(const CandleSeries& series)
{
    m_pendingLines.clear();
    if (series.empty() || m_ticks.empty()) return;
    double tickSize = m_tickSize;
    // The engine's configured tick size is authoritative when available.
    // Otherwise the user-editable instrument tick size is used.
    (void)tickSize;

    using namespace std::chrono;
    struct SessionTicks { std::int64_t day; TimestampNs open; std::vector<const Tick*> ticks; };
    std::map<std::int64_t, SessionTicks> sessions;
    const TimestampNs offset = duration_cast<nanoseconds>(minutes{m_sessionTimezoneMinutes}).count();
    for (const Tick& t : m_ticks) {
        const sys_time<nanoseconds> local{nanoseconds{t.timestamp + offset}};
        const auto day = floor<days>(local);
        const weekday weekDay{day};
        if (weekDay == Saturday || weekDay == Sunday) continue;
        const auto dateKey = static_cast<std::int64_t>(day.time_since_epoch().count());
        const int minute = static_cast<int>(duration_cast<minutes>(local - day).count());
        if (minute < m_sessionOpenMinute || minute >= m_sessionCloseMinute) continue;
        auto& session = sessions[dateKey];
        session.day = dateKey;
        session.open = duration_cast<nanoseconds>((day + minutes{m_sessionOpenMinute}).time_since_epoch()).count() - offset;
        session.ticks.push_back(&t);
    }
    if (sessions.empty()) return;
    auto selected = sessions.rbegin();
    const int offsetSessions = m_sessionChoice == 0 ? 0 : m_sessionChoice == 1 ? 1 : std::max(2, m_sessionsBack);
    for (int i = 0; i < offsetSessions && selected != sessions.rend(); ++i) ++selected;
    if (selected == sessions.rend()) return;
    const SessionTicks& session = selected->second;
    std::map<std::int64_t, Bucket> buckets;
    for (const Tick* t : session.ticks) {
        const auto px = static_cast<std::int64_t>(std::llround(t->price / tickSize));
        Bucket& b = buckets[px]; b.price = px; ++b.count;
        if (t->quantity >= m_largeTradeThreshold) ++b.largeTradeCount;
        if (t->side == TradeSide::Buy) { b.buy += t->quantity; if (t->quantity > b.largestBuy) { b.largestBuy=t->quantity; b.largestBuyTime=t->timestamp; b.largestBuyPrice=t->price; } }
        else if (t->side == TradeSide::Sell) { b.sell += t->quantity; if (t->quantity > b.largestSell) { b.largestSell=t->quantity; b.largestSellTime=t->timestamp; b.largestSellPrice=t->price; } }
        else b.unknown += t->quantity;
    }
    if (buckets.empty()) return;
    std::vector<const Bucket*> levels;
    for (const auto& [p, b] : buckets) { (void)p; levels.push_back(&b); }
    std::array<Choice, LevelCount> result{};
    std::array<double, LevelCount> exactPrice{};
    const double minVolume = std::max(0, m_minimumVolume);
    const double ratio = std::max(1.01, static_cast<double>(m_imbalanceRatio));
    auto pickMax = [&](auto score, Level which) {
        const Bucket* best = nullptr; double bestScore = -1;
        for (const Bucket* b : levels) { const double s = score(*b); if (s > bestScore) { best=b; bestScore=s; } }
        if (best && bestScore > 0) result[which] = best->price;
    };
    double totalVolume = 0;
    for (const auto* b : levels) totalVolume += b->total();
    pickMax([&](const Bucket& b){ return b.buy >= minVolume ? b.buy : 0; }, AggressiveBuying);
    pickMax([&](const Bucket& b){ return b.sell >= minVolume ? b.sell : 0; }, AggressiveSelling);
    pickMax([&](const Bucket& b){ return b.largestBuy >= minVolume ? b.largestBuy : 0; }, BiggestBuyExecution);
    pickMax([&](const Bucket& b){ return b.largestSell >= minVolume ? b.largestSell : 0; }, BiggestSellExecution);
    if (result[BiggestBuyExecution]) exactPrice[BiggestBuyExecution] = buckets.at(*result[BiggestBuyExecution]).largestBuyPrice;
    if (result[BiggestSellExecution]) exactPrice[BiggestSellExecution] = buckets.at(*result[BiggestSellExecution]).largestSellPrice;
    pickMax([&](const Bucket& b){ return b.delta() > 0 && b.total() >= minVolume ? b.delta() : 0; }, MaximumPositiveDelta);
    pickMax([&](const Bucket& b){ return b.delta() < 0 && b.total() >= minVolume ? -b.delta() : 0; }, MaximumNegativeDelta);
    pickMax([&](const Bucket& b){ return b.total() >= minVolume ? b.total() : 0; }, SessionPoc);

    // Rank contiguous same-side stacks by classified volume x ratio x length.
    for (int direction : {1, -1}) {
        double bestScore = 0; std::int64_t bestPrice = 0;
        for (std::size_t i = 0; i < levels.size();) {
            auto imbalance = [&](const Bucket& b) {
                const double buy = b.buy + 1.0, sell = b.sell + 1.0;
                return direction > 0 ? (b.buy >= minVolume && buy / sell >= ratio)
                                     : (b.sell >= minVolume && sell / buy >= ratio);
            };
            if (!imbalance(*levels[i])) { ++i; continue; }
            std::size_t j = i + 1;
            while (j < levels.size() && levels[j]->price == levels[j-1]->price + 1 && imbalance(*levels[j])) ++j;
            if (j - i >= static_cast<std::size_t>(m_minimumStack)) {
                double sumVol = 0, sumRatio = 0; const Bucket* strongest = levels[i];
                for (std::size_t k=i;k<j;++k) { sumVol += levels[k]->buy + levels[k]->sell; sumRatio += direction>0 ? (levels[k]->buy+1)/(levels[k]->sell+1) : (levels[k]->sell+1)/(levels[k]->buy+1); if (levels[k]->buy+levels[k]->sell > strongest->buy+strongest->sell) strongest=levels[k]; }
                const double score = sumVol * (sumRatio / static_cast<double>(j-i)) * static_cast<double>(j-i);
                if (score > bestScore) { bestScore=score; bestPrice=strongest->price; }
            }
            i = j;
        }
        if (bestScore > 0) result[direction > 0 ? TopBuyImbalance : TopSellImbalance] = bestPrice;
    }

    // Adjacent price-level delta sign flip, ranked by combined absolute delta.
    double flipScore = 0;
    for (std::size_t i=1;i<levels.size();++i) if (levels[i-1]->price+1 == levels[i]->price
        && levels[i-1]->delta()*levels[i]->delta()<0) {
        const double score=std::abs(levels[i-1]->delta())+std::abs(levels[i]->delta());
        if(score>flipScore){flipScore=score;result[DeltaFlip]=levels[i]->price;}
    }
    // Temporal rolling dominance flip. Kept separate from adjacent price flip.
    double rollingBuy=0, rollingSell=0; std::vector<const Tick*> window;
    int previousDominance=0;
    for(const Tick* t:session.ticks){ window.push_back(t); if(t->side==TradeSide::Buy) rollingBuy+=t->quantity; else if(t->side==TradeSide::Sell) rollingSell+=t->quantity;
        if(window.size()>static_cast<std::size_t>(m_observationTrades)){const Tick* old=window.front();window.erase(window.begin());if(old->side==TradeSide::Buy)rollingBuy-=old->quantity;else if(old->side==TradeSide::Sell)rollingSell-=old->quantity;}
        if(window.size()>=static_cast<std::size_t>(m_observationTrades)) {
            const int dominance = rollingBuy > rollingSell ? 1 : rollingSell > rollingBuy ? -1 : 0;
            if (dominance != 0 && previousDominance != 0 && dominance != previousDominance)
                result[TemporalDeltaFlip] = static_cast<std::int64_t>(std::llround(t->price / tickSize));
            if (dominance != 0) previousDominance = dominance;
        }
    }

    // Absorption and traps require subsequent evidence; no level is confirmed
    // until the configured forward observation window has elapsed.
    const std::size_t horizon=static_cast<std::size_t>(m_observationTrades);
    for(std::size_t i=0;i<session.ticks.size();++i){
        const Tick* t=session.ticks[i]; if(i+horizon>=session.ticks.size()) continue;
        const std::size_t end=i+horizon;
        const double displacement=std::abs(session.ticks[end]->price-t->price)/tickSize;
        const Bucket& b=buckets.at(static_cast<std::int64_t>(std::llround(t->price/tickSize)));
        const double sessionAverage=totalVolume/static_cast<double>(std::max<std::size_t>(1,levels.size()));
        double windowSideVolume=0;
        for(std::size_t k=i;k<end;++k) if(session.ticks[k]->side==t->side) windowSideVolume+=session.ticks[k]->quantity;
        const double evidenceScore = std::min(windowSideVolume / std::max(sessionAverage, 1e-9),
            static_cast<double>(m_adverseTicks) / std::max(displacement, 1.0));
        const bool evidence=(windowSideVolume>=minVolume && windowSideVolume>=sessionAverage*2.0
            && displacement<=m_adverseTicks && evidenceScore >= m_minimumEvidence);
        if(evidence && t->side==TradeSide::Buy) result[BuyAbsorption]=b.price;
        if(evidence && t->side==TradeSide::Sell) result[SellAbsorption]=b.price;
        const double adverse=(session.ticks[end]->price-t->price)/tickSize;
        if(t->side==TradeSide::Buy && t->quantity>=std::max(minVolume,totalVolume/static_cast<double>(session.ticks.size())*2.0) && adverse<=-m_adverseTicks) result[TrappedBuyers]=b.price;
        if(t->side==TradeSide::Sell && t->quantity>=std::max(minVolume,totalVolume/static_cast<double>(session.ticks.size())*2.0) && adverse>=m_adverseTicks) result[TrappedSellers]=b.price;
    }
    // Sweep: take out a prior session extreme, then confirm only on a later reclaim.
    if(selected.base() != sessions.begin()) {
        auto prev=std::next(selected);
        double prevHigh=-std::numeric_limits<double>::infinity(), prevLow=std::numeric_limits<double>::infinity();
        for(const Tick* t:prev->second.ticks){prevHigh=std::max(prevHigh,t->price);prevLow=std::min(prevLow,t->price);}
        bool above=false, below=false; double beyondVolume=0;
        for(const Tick* t:session.ticks){
            if(t->price>prevHigh){above=true;beyondVolume+=t->quantity;}
            else if(above&&t->price<=prevHigh){if(beyondVolume>=minVolume)result[LiquiditySweep]=static_cast<std::int64_t>(std::llround(prevHigh/tickSize));above=false;beyondVolume=0;}
            if(t->price<prevLow){below=true;beyondVolume+=t->quantity;}
            else if(below&&t->price>=prevLow){if(beyondVolume>=minVolume)result[LiquiditySweep]=static_cast<std::int64_t>(std::llround(prevLow/tickSize));below=false;beyondVolume=0;}
        }
    }
    // Intraday swing sweeps use only the preceding 20 trades to establish the
    // swing, then require a later reclaim and minimum executed volume outside it.
    constexpr std::size_t swingLookback=20;
    std::deque<std::size_t> highs,lows;
    bool highSweep=false,lowSweep=false;double highBeyond=0,lowBeyond=0;
    double activeHigh=0,activeLow=0;
    for(std::size_t i=0;i<session.ticks.size();++i){
        while(!highs.empty()&&highs.front()+swingLookback<i)highs.pop_front();
        while(!lows.empty()&&lows.front()+swingLookback<i)lows.pop_front();
        if(i>0){const std::size_t add=i-1;while(!highs.empty()&&session.ticks[highs.back()]->price<=session.ticks[add]->price)highs.pop_back();highs.push_back(add);while(!lows.empty()&&session.ticks[lows.back()]->price>=session.ticks[add]->price)lows.pop_back();lows.push_back(add);}
        if(i>=swingLookback&&!highs.empty()&&!lows.empty()){
            const double swingHigh=session.ticks[highs.front()]->price,swingLow=session.ticks[lows.front()]->price;
            const Tick* t=session.ticks[i];
            if(!highSweep&&t->price>swingHigh){highSweep=true;highBeyond=t->quantity;activeHigh=swingHigh;}
            else if(highSweep&&t->price>activeHigh)highBeyond+=t->quantity;
            else if(highSweep&&t->price<=activeHigh){if(highBeyond>=minVolume)result[LiquiditySweep]=static_cast<std::int64_t>(std::llround(activeHigh/tickSize));highSweep=false;highBeyond=0;}
            if(!lowSweep&&t->price<swingLow){lowSweep=true;lowBeyond=t->quantity;activeLow=swingLow;}
            else if(lowSweep&&t->price<activeLow)lowBeyond+=t->quantity;
            else if(lowSweep&&t->price>=activeLow){if(lowBeyond>=minVolume)result[LiquiditySweep]=static_cast<std::int64_t>(std::llround(activeLow/tickSize));lowSweep=false;lowBeyond=0;}
        }
    }

    std::size_t first=series.size()-1,last=0; bool have=false;
    for(std::size_t i=0;i<series.size();++i){const auto local= sys_time<nanoseconds>{nanoseconds{series[i].openTime+offset}}; if(static_cast<std::int64_t>(floor<days>(local).time_since_epoch().count())==session.day){first=std::min(first,i);last=i;have=true;}}
    if(!have){first=0;last=series.size()-1;}
    for(std::size_t k=0;k<LevelCount;++k){
        if(!m_show[k]||!result[k])continue;
        IndicatorLine line; line.color=m_colors[k]; line.lineWidth=1.8f; line.label=kNames[k];
        const auto bucketIt=buckets.find(*result[k]);
        const Bucket emptyBucket{};
        const Bucket& bucket=bucketIt==buckets.end()?emptyBucket:bucketIt->second;
        if(k==AggressiveBuying) line.label += " | volume="+std::to_string(bucket.buy)+" | share="+std::to_string(totalVolume>0?100.0*bucket.buy/totalVolume:0.0)+"%";
        if(k==AggressiveSelling) line.label += " | volume="+std::to_string(bucket.sell)+" | share="+std::to_string(totalVolume>0?100.0*bucket.sell/totalVolume:0.0)+"%";
        if(k==BiggestBuyExecution) line.label += " | size="+std::to_string(bucket.largestBuy)+" | time(ns)="+std::to_string(bucket.largestBuyTime);
        if(k==BiggestSellExecution) line.label += " | size="+std::to_string(bucket.largestSell)+" | time(ns)="+std::to_string(bucket.largestSellTime);
        const double price=exactPrice[k]>0?exactPrice[k]:static_cast<double>(*result[k])*tickSize;
        line.points={{first,price},{last,price}}; m_pendingLines.push_back(std::move(line));
    }
}

} // namespace vc
