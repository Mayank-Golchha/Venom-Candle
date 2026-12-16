#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include <imgui.h>

namespace vc::ui {

struct OrderFlowPoint {
    std::int64_t timeNs = 0;
    double price = 0.0;
    double volume = 0.0;
};

struct OrderFlowQuoteEntry {
    std::size_t instrumentIndex = 0;
    std::string symbol;       // Display ticker, e.g. "SBIN"
    std::string fullSymbol;   // Broker symbol key, e.g. "NSE:SBIN-EQ"
    std::string name;         // Company name
    double last = 0.0;
    double previousClose = 0.0;
    double change = 0.0;
    double changePercent = 0.0;
    double dayHigh = 0.0;
    double dayLow = 0.0;
    double bid = 0.0;
    double ask = 0.0;
    double volume = 0.0;
    bool hasPreviousClose = false;
    std::vector<OrderFlowPoint> intraday; // Actual historical + live intraday points
};

struct OrderFlowSectorEntry {
    std::string label;
    double changePercent = 0.0;
    int constituentCount = 0;
    std::vector<std::string> constituentSymbols; // Display tickers belonging to this sector
    bool valid = false;
};

struct OrderFlowPanelState {
    std::string hoveredSymbol;   // Shared symbol key for line <-> card bidirectional hover
    std::string pinnedSymbol;    // Clicked/selected symbol key
    std::string hoveredSector;   // Hovered sector label to highlight constituent stocks
    bool showConnectors = true;
};

namespace detail {

inline float mapPctToY(double pct, float yTop, float yBottom) noexcept {
    const float yMid = 0.5f * (yTop + yBottom);
    const float halfH = 0.5f * (yBottom - yTop);
    const double clamped = std::clamp(pct, -5.0, 5.0);
    const double sign = clamped >= 0.0 ? 1.0 : -1.0;
    const double norm = std::pow(std::abs(clamped) / 5.0, 0.52);
    return yMid - static_cast<float>(sign * norm) * halfH;
}

// Maps an epoch nanosecond timestamp to [0, 1] across the NSE session (09:15 - 15:30 IST).
inline float mapTimeToSessionNorm(std::int64_t timeNs) noexcept {
    if (timeNs <= 0) return 0.5f;
    constexpr std::int64_t kIstOffsetSec = 330LL * 60LL;
    constexpr std::int64_t kMarketOpenSec = 9LL * 3600LL + 15LL * 60LL;  // 09:15 IST
    constexpr std::int64_t kMarketCloseSec = 15LL * 3600LL + 30LL * 60LL; // 15:30 IST
    constexpr double kSessionSpan = static_cast<double>(kMarketCloseSec - kMarketOpenSec);
    const std::int64_t secOfDay = ((timeNs / 1'000'000'000LL) + kIstOffsetSec) % 86400LL;
    const double t = static_cast<double>(secOfDay - kMarketOpenSec) / kSessionSpan;
    return static_cast<float>(std::clamp(t, 0.0, 1.0));
}

inline float distPointToSegmentSq(ImVec2 p, ImVec2 a, ImVec2 b) noexcept {
    const float vx = b.x - a.x;
    const float vy = b.y - a.y;
    const float wx = p.x - a.x;
    const float wy = p.y - a.y;
    const float lenSq = vx * vx + vy * vy;
    if (lenSq <= 1e-6f) return wx * wx + wy * wy;
    const float t = std::clamp((wx * vx + wy * vy) / lenSq, 0.0f, 1.0f);
    const float px = a.x + t * vx;
    const float py = a.y + t * vy;
    const float dx = p.x - px;
    const float dy = p.y - py;
    return dx * dx + dy * dy;
}

inline void drawBezierRibbon(ImDrawList* dl, ImVec2 p0, ImVec2 p3, ImU32 col, float thickness = 1.2f) {
    const float dx = (p3.x - p0.x) * 0.48f;
    const ImVec2 p1(p0.x + dx, p0.y);
    const ImVec2 p2(p3.x - dx, p3.y);
    dl->AddBezierCubic(p0, p1, p2, p3, col, thickness, 20);
}

inline int strengthScore(double pct) noexcept {
    const double a = std::abs(pct);
    if (a >= 4.0) return 5;
    if (a >= 2.5) return 4;
    if (a >= 1.2) return 3;
    if (a >= 0.4) return 2;
    return 1;
}

inline const char* classificationLabel(double pct) noexcept {
    if (pct >= 1.5) return "Strong Bullish";
    if (pct > 0.05) return "Bullish";
    if (pct <= -1.5) return "Strong Bearish";
    if (pct < -0.05) return "Bearish";
    return "Neutral";
}

inline void drawMiniSparkline(ImDrawList* dl, ImVec2 minP, ImVec2 maxP,
                              const OrderFlowQuoteEntry& item, ImU32 col) {
    if (item.intraday.size() < 2 || maxP.x <= minP.x + 4.0f || maxP.y <= minP.y + 4.0f) return;
    double lo = item.intraday.front().price;
    double hi = lo;
    for (const auto& pt : item.intraday) {
        if (pt.price < lo) lo = pt.price;
        if (pt.price > hi) hi = pt.price;
    }
    const double span = std::max(hi - lo, std::max(std::abs(hi) * 1e-5, 1e-5));
    const std::size_t n = item.intraday.size();
    const std::size_t step = std::max<std::size_t>(1, n / 24);
    ImVec2 prev{};
    bool hasPrev = false;
    for (std::size_t i = 0; i < n; i += step) {
        const float x = minP.x + (maxP.x - minP.x) * static_cast<float>(i) / static_cast<float>(n - 1);
        const float y = maxP.y - static_cast<float>((item.intraday[i].price - lo) / span) * (maxP.y - minP.y);
        const ImVec2 cur(x, y);
        if (hasPrev) dl->AddLine(prev, cur, col, 1.2f);
        prev = cur;
        hasPrev = true;
    }
    const ImVec2 lastPt(maxP.x, maxP.y - static_cast<float>((item.intraday.back().price - lo) / span) * (maxP.y - minP.y));
    if (hasPrev) dl->AddLine(prev, lastPt, col, 1.2f);
}

inline void drawDetailCard(ImDrawList* dl, ImVec2 minP, ImVec2 maxP,
                           const OrderFlowQuoteEntry& item, bool bullish,
                           bool highlighted, bool hovered, bool& openChartClicked) {
    const ImU32 bgCol = bullish
        ? (highlighted ? IM_COL32(16, 46, 38, 250) : IM_COL32(10, 26, 22, 245))
        : (highlighted ? IM_COL32(52, 18, 25, 250) : IM_COL32(28, 12, 16, 245));
    const ImU32 borderCol = bullish
        ? (highlighted ? IM_COL32(72, 245, 175, 255) : IM_COL32(34, 148, 108, 195))
        : (highlighted ? IM_COL32(255, 105, 120, 255) : IM_COL32(172, 52, 66, 195));
    const ImU32 accentCol = bullish ? IM_COL32(48, 226, 156, 255) : IM_COL32(248, 86, 100, 255);

    dl->AddRectFilled(minP, maxP, bgCol, 6.0f);
    dl->AddRect(minP, maxP, borderCol, 6.0f, 0, highlighted ? 1.8f : 1.1f);

    const float pad = 10.0f;
    // Symbol + Name
    dl->AddText(ImVec2(minP.x + pad, minP.y + pad), IM_COL32(238, 244, 250, 255), item.symbol.c_str());
    std::string comp = item.name;
    if (comp.size() > 20) comp = comp.substr(0, 19) + "...";
    dl->AddText(ImVec2(minP.x + pad + 92.0f, minP.y + pad), IM_COL32(138, 152, 168, 230), comp.c_str());

    // Status pill + Score
    const int score = strengthScore(item.changePercent);
    char pill[32]{};
    std::snprintf(pill, sizeof(pill), "%s (%d/5)", bullish ? "BULLISH" : "BEARISH", score);
    const ImVec2 pSz = ImGui::CalcTextSize(pill);
    const ImVec2 spMin(minP.x + pad, minP.y + pad + 20.0f);
    const ImVec2 spMax(spMin.x + pSz.x + 10.0f, spMin.y + 17.0f);
    dl->AddRectFilled(spMin, spMax,
                      bullish ? IM_COL32(22, 118, 84, 220) : IM_COL32(142, 38, 52, 220), 3.0f);
    dl->AddText(ImVec2(spMin.x + 5.0f, spMin.y + 1.0f), IM_COL32(242, 248, 246, 255), pill);

    // Open Chart mini button on top-right
    const ImVec2 btnMin(maxP.x - 56.0f, minP.y + pad);
    const ImVec2 btnMax(maxP.x - pad, minP.y + pad + 18.0f);
    ImGui::SetCursorScreenPos(btnMin);
    ImGui::PushID(static_cast<int>(item.instrumentIndex) + (bullish ? 700000 : 800000));
    if (ImGui::InvisibleButton("##open-chart", ImVec2(btnMax.x - btnMin.x, btnMax.y - btnMin.y))) {
        openChartClicked = true;
    }
    const bool btnHov = ImGui::IsItemHovered();
    ImGui::PopID();
    dl->AddRectFilled(btnMin, btnMax, btnHov ? IM_COL32(55, 68, 84, 240) : IM_COL32(30, 38, 48, 220), 3.0f);
    dl->AddText(ImVec2(btnMin.x + 6.0f, btnMin.y + 2.0f), IM_COL32(215, 224, 234, 255), "Chart");

    // Large % + LTP
    char pctBuf[24]{};
    std::snprintf(pctBuf, sizeof(pctBuf), "%+.2f%%", item.changePercent);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 1.35f,
                ImVec2(minP.x + pad, minP.y + 52.0f), accentCol, pctBuf);
    char ltpBuf[48]{};
    std::snprintf(ltpBuf, sizeof(ltpBuf), "%.2f (%+.2f)", item.last, item.change);
    dl->AddText(ImVec2(minP.x + pad, minP.y + 78.0f), IM_COL32(188, 200, 214, 255), ltpBuf);

    // Intraday chart on right half
    const ImVec2 gMin(minP.x + (maxP.x - minP.x) * 0.46f, minP.y + 34.0f);
    const ImVec2 gMax(maxP.x - pad, maxP.y - 68.0f);
    if (gMax.x > gMin.x + 20.0f && gMax.y > gMin.y + 16.0f) {
        if (item.intraday.size() >= 2) {
            drawMiniSparkline(dl, gMin, gMax, item, accentCol);
        } else {
            dl->AddText(ImVec2(gMin.x + 4.0f, 0.5f * (gMin.y + gMax.y) - 6.0f),
                        IM_COL32(110, 122, 138, 200), "History loading...");
        }
    }

    // Bid / Ask / Volume profile row (only real values, no fabrication)
    const float profY = maxP.y - 60.0f;
    if (item.bid > 0.0 || item.ask > 0.0) {
        char baBuf[64]{};
        std::snprintf(baBuf, sizeof(baBuf), "Bid %.2f  |  Ask %.2f", item.bid, item.ask);
        dl->AddText(ImVec2(minP.x + pad, profY), IM_COL32(158, 174, 190, 240), baBuf);
    } else if (item.volume > 0.0) {
        char vBuf[48]{};
        std::snprintf(vBuf, sizeof(vBuf), "Vol %.0f (L2 depth unavailable)", item.volume);
        dl->AddText(ImVec2(minP.x + pad, profY), IM_COL32(126, 138, 152, 220), vBuf);
    } else {
        dl->AddText(ImVec2(minP.x + pad, profY), IM_COL32(115, 126, 140, 210), "L2 depth unavailable");
    }

    // Footer: Intraday Low / Zone / High (from real intraday data)
    const float footY = maxP.y - 34.0f;
    if (item.dayLow > 0.0 && item.dayHigh > 0.0) {
        char lowBuf[24]{}, zoneBuf[36]{}, highBuf[24]{};
        std::snprintf(lowBuf, sizeof(lowBuf), "%.2f", item.dayLow);
        std::snprintf(zoneBuf, sizeof(zoneBuf), "%.2f - %.2f", item.dayLow, item.dayHigh);
        std::snprintf(highBuf, sizeof(highBuf), "%.2f", item.dayHigh);

        dl->AddText(ImVec2(minP.x + pad, footY), IM_COL32(124, 138, 154, 235), "LOW");
        dl->AddText(ImVec2(minP.x + pad, footY + 13.0f), IM_COL32(226, 234, 242, 255), lowBuf);

        const float midX = 0.5f * (minP.x + maxP.x) - 36.0f;
        dl->AddText(ImVec2(midX, footY), IM_COL32(124, 138, 154, 235), "RANGE");
        dl->AddText(ImVec2(midX, footY + 13.0f), IM_COL32(226, 234, 242, 255), zoneBuf);

        dl->AddText(ImVec2(maxP.x - pad - 52.0f, footY), IM_COL32(124, 138, 154, 235), "HIGH");
        dl->AddText(ImVec2(maxP.x - pad - 52.0f, footY + 13.0f), IM_COL32(226, 234, 242, 255), highBuf);
    } else {
        dl->AddText(ImVec2(minP.x + pad, footY + 6.0f), IM_COL32(115, 126, 140, 210), "Intraday high/low unavailable");
    }
    (void)hovered;
}

} // namespace detail

inline void drawOrderFlowMarketPanel(
    const std::vector<OrderFlowQuoteEntry>& quotes,
    const std::vector<OrderFlowSectorEntry>& sectors,
    double niftyChangePercent,
    OrderFlowPanelState& state,
    int& openChartInstrumentIdx)
{
    openChartInstrumentIdx = -1;

    std::size_t upCount = 0, flatCount = 0, downCount = 0;
    std::vector<const OrderFlowQuoteEntry*> bullishList;
    std::vector<const OrderFlowQuoteEntry*> bearishList;
    const OrderFlowQuoteEntry* leadingStock = nullptr;
    const OrderFlowQuoteEntry* laggingStock = nullptr;

    for (const auto& q : quotes) {
        if (!leadingStock || q.changePercent > leadingStock->changePercent) leadingStock = &q;
        if (!laggingStock || q.changePercent < laggingStock->changePercent) laggingStock = &q;
        if (q.changePercent > 0.02) {
            ++upCount;
            bullishList.push_back(&q);
        } else if (q.changePercent < -0.02) {
            ++downCount;
            bearishList.push_back(&q);
        } else {
            ++flatCount;
            bullishList.push_back(&q);
        }
    }
    std::sort(bullishList.begin(), bullishList.end(),
              [](const auto* a, const auto* b) { return a->changePercent > b->changePercent; });
    std::sort(bearishList.begin(), bearishList.end(),
              [](const auto* a, const auto* b) { return a->changePercent < b->changePercent; });

    std::vector<OrderFlowSectorEntry> sortedSectors = sectors;
    std::sort(sortedSectors.begin(), sortedSectors.end(),
              [](const auto& a, const auto& b) { return a.changePercent > b.changePercent; });

    // Build set of stocks in hovered sector (if any)
    std::unordered_set<std::string> sectorHighlightSymbols;
    if (!state.hoveredSector.empty()) {
        for (const auto& s : sortedSectors) {
            if (s.label == state.hoveredSector) {
                for (const auto& sym : s.constituentSymbols) sectorHighlightSymbols.insert(sym);
                break;
            }
        }
    }

    // Outer container
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.024f, 0.030f, 0.041f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.12f, 0.15f, 0.20f, 1.0f));
    ImGui::BeginChild("##orderflow-market-panel", ImVec2(0, 680), true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor(2);

    const ImVec2 panelOrigin = ImGui::GetCursorScreenPos();
    const ImVec2 panelAvail = ImGui::GetContentRegionAvail();
    auto* dl = ImGui::GetWindowDrawList();

    // -----------------------------------------------------------------------
    // TOP MARKET OVERVIEW BAR
    // -----------------------------------------------------------------------
    const std::time_t nowT = std::time(nullptr);
    std::tm tmNow{};
#if defined(_WIN32)
    localtime_s(&tmNow, &nowT);
#else
    localtime_r(&nowT, &tmNow);
#endif
    char timeBuf[16]{};
    std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", tmNow.tm_hour, tmNow.tm_min);

    ImGui::TextColored(ImVec4(0.84f, 0.88f, 0.94f, 1.0f), "NIFTY 50 STOCK FLOW");
    ImGui::SameLine(0, 14);
    ImGui::TextColored(ImVec4(0.22f, 0.85f, 0.58f, 1.0f), "%zu up", upCount);
    ImGui::SameLine(0, 6); ImGui::TextDisabled("·"); ImGui::SameLine(0, 6);
    ImGui::TextColored(ImVec4(0.66f, 0.72f, 0.80f, 1.0f), "%zu flat", flatCount);
    ImGui::SameLine(0, 6); ImGui::TextDisabled("·"); ImGui::SameLine(0, 6);
    ImGui::TextColored(ImVec4(0.96f, 0.34f, 0.40f, 1.0f), "%zu down", downCount);
    ImGui::SameLine(0, 6);
    ImGui::TextDisabled("of %zu  |  NIFTY 50 %+.2f%%  |  %s", quotes.size(), niftyChangePercent, timeBuf);

    if (leadingStock && laggingStock) {
        ImGui::SameLine(0, 16);
        ImGui::TextColored(ImVec4(0.22f, 0.85f, 0.58f, 1.0f), "Lead: %s %+.2f%%",
                           leadingStock->symbol.c_str(), leadingStock->changePercent);
        ImGui::SameLine(0, 12);
        ImGui::TextColored(ImVec4(0.96f, 0.34f, 0.40f, 1.0f), "Lag: %s %+.2f%%",
                           laggingStock->symbol.c_str(), laggingStock->changePercent);
    }

    if (!state.pinnedSymbol.empty()) {
        ImGui::SameLine(std::max(500.0f, panelAvail.x - 135.0f));
        if (ImGui::SmallButton(("Unpin " + state.pinnedSymbol).c_str())) state.pinnedSymbol.clear();
    }

    const float bodyTop = ImGui::GetCursorScreenPos().y + 6.0f;
    const float bodyH = std::max(520.0f, panelOrigin.y + panelAvail.y - bodyTop - 4.0f);
    const float bodyLeft = panelOrigin.x;
    const float bodyW = panelAvail.x;

    // Layout: [Sector Panel (155px)] [Main 50-Stock Flow Chart (38%)] [Right Bullish/Bearish Zones]
    const float sectorW = 160.0f;
    const float flowLeft = bodyLeft + sectorW + 8.0f;
    const float flowW = std::max(260.0f, bodyW * 0.36f);
    const float rightX = flowLeft + flowW + 10.0f;
    const float rightW = std::max(280.0f, bodyLeft + bodyW - rightX);

    // -----------------------------------------------------------------------
    // 1. INDEPENDENT SECTOR PERFORMANCE PANEL (Left Column)
    // -----------------------------------------------------------------------
    {
        const ImVec2 sMin(bodyLeft, bodyTop);
        const ImVec2 sMax(bodyLeft + sectorW, bodyTop + bodyH);
        dl->AddRectFilled(sMin, sMax, IM_COL32(10, 13, 18, 235), 6.0f);
        dl->AddRect(sMin, sMax, IM_COL32(34, 42, 54, 180), 6.0f);
        dl->AddText(ImVec2(sMin.x + 8.0f, sMin.y + 6.0f), IM_COL32(180, 192, 208, 255), "SECTORS (NIFTY 50)");
        if (!sortedSectors.empty()) {
            char leadSec[40]{}, lagSec[40]{};
            std::snprintf(leadSec, sizeof(leadSec), "+ %s %+.2f%%", sortedSectors.front().label.c_str(), sortedSectors.front().changePercent);
            std::snprintf(lagSec, sizeof(lagSec), "- %s %+.2f%%", sortedSectors.back().label.c_str(), sortedSectors.back().changePercent);
            dl->AddText(ImVec2(sMin.x + 8.0f, sMin.y + 22.0f), IM_COL32(48, 222, 154, 235), leadSec);
            dl->AddText(ImVec2(sMin.x + 8.0f, sMin.y + 35.0f), IM_COL32(246, 86, 100, 235), lagSec);
        }

        state.hoveredSector.clear();
        const float listTop = sMin.y + 54.0f;
        const float rowH = 26.0f;
        const std::size_t maxRows = std::min<std::size_t>(
            sortedSectors.size(),
            static_cast<std::size_t>(std::max(1.0f, (sMax.y - listTop - 6.0f) / (rowH + 3.0f))));
        for (std::size_t i = 0; i < maxRows; ++i) {
            const auto& sec = sortedSectors[i];
            const ImVec2 rMin(sMin.x + 6.0f, listTop + static_cast<float>(i) * (rowH + 3.0f));
            const ImVec2 rMax(sMax.x - 6.0f, rMin.y + rowH);

            ImGui::SetCursorScreenPos(rMin);
            ImGui::PushID(static_cast<int>(i) + 90000);
            ImGui::InvisibleButton("##sector-row", ImVec2(rMax.x - rMin.x, rowH));
            const bool hov = ImGui::IsItemHovered();
            ImGui::PopID();
            if (hov) state.hoveredSector = sec.label;

            const bool pos = sec.changePercent >= 0.0;
            const ImU32 rBg = hov ? (pos ? IM_COL32(18, 52, 42, 240) : IM_COL32(54, 18, 24, 240))
                                  : IM_COL32(14, 18, 25, 220);
            dl->AddRectFilled(rMin, rMax, rBg, 4.0f);
            if (hov) dl->AddRect(rMin, rMax, pos ? IM_COL32(48, 226, 156, 220) : IM_COL32(248, 86, 100, 220), 4.0f);

            std::string lbl = sec.label;
            if (lbl.rfind("NIFTY ", 0) == 0) lbl = lbl.substr(6);
            if (lbl.size() > 14) lbl.resize(14);
            dl->AddText(ImVec2(rMin.x + 6.0f, rMin.y + 3.0f), IM_COL32(218, 226, 236, 255), lbl.c_str());

            char pBuf[16]{};
            std::snprintf(pBuf, sizeof(pBuf), "%+.2f%%", sec.changePercent);
            const ImVec2 pSz = ImGui::CalcTextSize(pBuf);
            dl->AddText(ImVec2(rMax.x - pSz.x - 5.0f, rMin.y + 3.0f),
                        pos ? IM_COL32(48, 226, 156, 255) : IM_COL32(248, 86, 100, 255), pBuf);

            // Strength bar
            const float barW = (rMax.x - rMin.x - 12.0f) * static_cast<float>(std::clamp(std::abs(sec.changePercent) / 3.0, 0.05, 1.0));
            dl->AddRectFilled(ImVec2(rMin.x + 6.0f, rMax.y - 5.0f),
                              ImVec2(rMin.x + 6.0f + barW, rMax.y - 2.0f),
                              pos ? IM_COL32(44, 214, 148, 200) : IM_COL32(244, 82, 96, 200), 1.5f);
        }
    }

    // -----------------------------------------------------------------------
    // 2. MAIN 50-STOCK PERFORMANCE FLOW CHART
    // -----------------------------------------------------------------------
    const float chartLeft = flowLeft + 34.0f;
    const float chartRight = flowLeft + flowW - 14.0f;
    const float chartTop = bodyTop + 14.0f;
    const float chartBot = bodyTop + bodyH - 22.0f;
    const float yMid = 0.5f * (chartTop + chartBot);

    dl->AddRectFilled(ImVec2(flowLeft, bodyTop), ImVec2(flowLeft + flowW, bodyTop + bodyH), IM_COL32(7, 9, 13, 240), 6.0f);

    // Y-axis scale + subtle grid
    constexpr std::array<double, 13> yTicks{5.0, 3.0, 2.0, 1.0, 0.5, 0.1, 0.0, -0.1, -0.5, -1.0, -2.0, -3.0, -5.0};
    for (double tv : yTicks) {
        const float ty = detail::mapPctToY(tv, chartTop, chartBot);
        char tBuf[12]{};
        if (tv == 0.0) std::snprintf(tBuf, sizeof(tBuf), "0%%");
        else if (std::abs(tv) >= 1.0) std::snprintf(tBuf, sizeof(tBuf), "%+.0f%%", tv);
        else std::snprintf(tBuf, sizeof(tBuf), "%+.1f%%", tv);
        dl->AddText(ImVec2(flowLeft + 4.0f, ty - 6.0f), IM_COL32(118, 130, 148, 215), tBuf);
        dl->AddLine(ImVec2(chartLeft, ty), ImVec2(chartRight, ty),
                    tv == 0.0 ? IM_COL32(165, 180, 200, 160) : IM_COL32(36, 44, 56, 85),
                    tv == 0.0 ? 1.4f : 1.0f);
    }

    // X-axis time labels
    const std::array<const char*, 6> timeLabels{"09:15", "10:30", "11:45", "13:00", "14:15", "15:30"};
    for (std::size_t t = 0; t < timeLabels.size(); ++t) {
        const float tx = chartLeft + (chartRight - chartLeft) * static_cast<float>(t) / static_cast<float>(timeLabels.size() - 1);
        dl->AddLine(ImVec2(tx, chartTop), ImVec2(tx, chartBot), IM_COL32(36, 44, 56, 70), 1.0f);
        dl->AddText(ImVec2(tx - 12.0f, chartBot + 4.0f), IM_COL32(110, 122, 140, 220), timeLabels[t]);
    }

    // Build screen-space polyline for every stock and perform mouse hit-testing
    struct StockLine {
        const OrderFlowQuoteEntry* entry = nullptr;
        std::vector<ImVec2> pts;
        bool bullish = true;
    };
    std::vector<StockLine> lines;
    lines.reserve(quotes.size());

    const ImVec2 mouse = ImGui::GetMousePos();
    const bool mouseInChart = mouse.x >= chartLeft - 6.0f && mouse.x <= chartRight + 6.0f &&
                              mouse.y >= chartTop - 6.0f && mouse.y <= chartBot + 6.0f;
    std::string nextHoveredFromChart;
    float bestDistSq = 64.0f; // 8px hit radius

    for (const auto& q : quotes) {
        if (q.intraday.empty() || !q.hasPreviousClose || q.previousClose <= 0.0) continue;
        StockLine line;
        line.entry = &q;
        line.bullish = q.changePercent >= 0.0;

        const std::size_t n = q.intraday.size();
        const std::size_t step = std::max<std::size_t>(1, n / 48);
        line.pts.reserve(50);
        for (std::size_t i = 0; i < n; i += step) {
            const float xNorm = detail::mapTimeToSessionNorm(q.intraday[i].timeNs);
            const double pct = ((q.intraday[i].price - q.previousClose) / q.previousClose) * 100.0;
            line.pts.emplace_back(chartLeft + (chartRight - chartLeft) * xNorm,
                                  detail::mapPctToY(pct, chartTop, chartBot));
        }
        // Always include the latest live point
        const float lastXNorm = detail::mapTimeToSessionNorm(q.intraday.back().timeNs);
        const ImVec2 lastPt(chartLeft + (chartRight - chartLeft) * lastXNorm,
                            detail::mapPctToY(q.changePercent, chartTop, chartBot));
        if (line.pts.empty() || std::abs(line.pts.back().x - lastPt.x) > 0.5f || std::abs(line.pts.back().y - lastPt.y) > 0.5f) {
            line.pts.push_back(lastPt);
        }

        if (mouseInChart && line.pts.size() >= 2) {
            for (std::size_t k = 1; k < line.pts.size(); ++k) {
                const float dSq = detail::distPointToSegmentSq(mouse, line.pts[k - 1], line.pts[k]);
                if (dSq < bestDistSq) {
                    bestDistSq = dSq;
                    nextHoveredFromChart = q.symbol;
                }
            }
        }
        lines.push_back(std::move(line));
    }

    if (mouseInChart) {
        state.hoveredSymbol = nextHoveredFromChart;
        if (!nextHoveredFromChart.empty() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            state.pinnedSymbol = (state.pinnedSymbol == nextHoveredFromChart) ? std::string{} : nextHoveredFromChart;
        }
    }

    const std::string activeSymbol = !state.hoveredSymbol.empty() ? state.hoveredSymbol : state.pinnedSymbol;
    const bool hasFocus = !activeSymbol.empty() || !sectorHighlightSymbols.empty();

    // Draw dimmed/normal lines first, highlighted line(s) on top
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& line : lines) {
            if (line.pts.size() < 2) continue;
            const bool isActive = (!activeSymbol.empty() && line.entry->symbol == activeSymbol) ||
                                  sectorHighlightSymbols.contains(line.entry->symbol);
            if ((pass == 0 && isActive) || (pass == 1 && !isActive)) continue;

            const int alpha = isActive ? 255 : (hasFocus ? 28 : 135);
            const float thickness = isActive ? 2.6f : 1.25f;
            const ImU32 col = line.bullish ? IM_COL32(44, 218, 152, alpha) : IM_COL32(246, 84, 98, alpha);
            if (isActive) {
                const ImU32 glowCol = line.bullish ? IM_COL32(44, 218, 152, 65) : IM_COL32(246, 84, 98, 65);
                dl->AddPolyline(line.pts.data(), static_cast<int>(line.pts.size()), glowCol, ImDrawFlags_None, 6.0f);
            }
            dl->AddPolyline(line.pts.data(), static_cast<int>(line.pts.size()), col, ImDrawFlags_None, thickness);
            if (isActive) {
                dl->AddCircleFilled(line.pts.back(), 3.6f, col);
            }
        }
    }

    // Hover tooltip when hovering a line in the flow chart
    if (mouseInChart && !state.hoveredSymbol.empty()) {
        for (const auto& q : quotes) {
            if (q.symbol == state.hoveredSymbol) {
                ImGui::BeginTooltip();
                ImGui::Text("%s — %s", q.symbol.c_str(), q.name.c_str());
                ImGui::TextColored(q.changePercent >= 0.0 ? ImVec4(0.22f, 0.85f, 0.58f, 1.0f)
                                                          : ImVec4(0.96f, 0.34f, 0.40f, 1.0f),
                                   "%+.2f%%  |  LTP %.2f  (%s)", q.changePercent, q.last,
                                   detail::classificationLabel(q.changePercent));
                if (q.dayLow > 0.0 && q.dayHigh > 0.0) {
                    ImGui::TextDisabled("High: %.2f  |  Low: %.2f", q.dayHigh, q.dayLow);
                }
                ImGui::EndTooltip();
                break;
            }
        }
    }

    // -----------------------------------------------------------------------
    // 3. RIGHT PANEL: BULLISH & BEARISH STOCK CARDS + DETAIL PANELS
    // -----------------------------------------------------------------------
    const float zoneGap = 10.0f;
    const float zoneH = (bodyH - zoneGap) * 0.5f;
    std::string nextHoveredFromCards;
    bool anyCardHovered = false;

    const auto drawZone = [&](bool bullish,
                              const std::vector<const OrderFlowQuoteEntry*>& list,
                              float zTop) {
        const ImVec2 zMin(rightX, zTop);
        const ImVec2 zMax(rightX + rightW, zTop + zoneH);
        const ImU32 zBg = bullish ? IM_COL32(8, 20, 18, 230) : IM_COL32(22, 10, 14, 230);
        const ImU32 zBd = bullish ? IM_COL32(34, 148, 108, 180) : IM_COL32(168, 48, 62, 180);
        dl->AddRectFilled(zMin, zMax, zBg, 8.0f);
        dl->AddRect(zMin, zMax, zBd, 8.0f, 0, 1.2f);

        if (quotes.empty()) {
            dl->AddText(ImVec2(zMin.x + 16.0f, 0.5f * (zMin.y + zMax.y) - 6.0f),
                        IM_COL32(130, 144, 160, 220), "Loading Nifty 50 stock quotes & intraday history...");
            return;
        }

        const float pad = 8.0f;
        const float innerW = rightW - pad * 2.0f;
        const float innerH = zoneH - pad * 2.0f;
        const float gridW = innerW * 0.62f;
        const float detailW = innerW - gridW - 8.0f;

        // 3-column grid of compact stock cards (up to 18)
        const int cols = 3;
        const int rows = 6;
        const float cGap = 5.0f;
        const float cardW = (gridW - cGap * (cols - 1)) / cols;
        const float cardH = (innerH - cGap * (rows - 1)) / rows;
        const std::size_t gridCount = std::min<std::size_t>(static_cast<std::size_t>(cols * rows), list.size());

        for (std::size_t i = 0; i < gridCount; ++i) {
            const auto* item = list[i];
            const int r = static_cast<int>(i) / cols;
            const int c = static_cast<int>(i) % cols;
            const ImVec2 cMin(zMin.x + pad + static_cast<float>(c) * (cardW + cGap),
                              zMin.y + pad + static_cast<float>(r) * (cardH + cGap));
            const ImVec2 cMax(cMin.x + cardW, cMin.y + cardH);

            ImGui::SetCursorScreenPos(cMin);
            ImGui::PushID(static_cast<int>(item->instrumentIndex) + (bullish ? 100000 : 200000));
            const bool clicked = ImGui::InvisibleButton("##of-card", ImVec2(cardW, cardH));
            const bool hov = ImGui::IsItemHovered();
            ImGui::PopID();

            if (hov) {
                anyCardHovered = true;
                nextHoveredFromCards = item->symbol;
            }
            if (clicked) {
                state.pinnedSymbol = (state.pinnedSymbol == item->symbol) ? std::string{} : item->symbol;
            }

            const bool isHighlighted = (!activeSymbol.empty() && item->symbol == activeSymbol) ||
                                       sectorHighlightSymbols.contains(item->symbol);
            const ImU32 cBg = bullish
                ? (isHighlighted ? IM_COL32(20, 56, 46, 255) : IM_COL32(11, 28, 24, 240))
                : (isHighlighted ? IM_COL32(58, 20, 28, 255) : IM_COL32(30, 13, 17, 240));
            const ImU32 cBd = bullish
                ? (isHighlighted ? IM_COL32(72, 245, 175, 255) : IM_COL32(34, 135, 98, 170))
                : (isHighlighted ? IM_COL32(255, 105, 120, 255) : IM_COL32(152, 48, 60, 170));
            const ImU32 pctCol = bullish ? IM_COL32(48, 226, 156, 255) : IM_COL32(248, 86, 100, 255);

            dl->AddRectFilled(cMin, cMax, cBg, 4.0f);
            dl->AddRect(cMin, cMax, cBd, 4.0f, 0, isHighlighted ? 1.7f : 1.0f);

            std::string sym = item->symbol;
            if (sym.size() > 11) sym.resize(11);
            dl->AddText(ImVec2(cMin.x + 6.0f, cMin.y + 4.0f), IM_COL32(232, 239, 246, 255), sym.c_str());

            char pBuf[20]{};
            std::snprintf(pBuf, sizeof(pBuf), "%+.2f%%", item->changePercent);
            dl->AddText(ImVec2(cMin.x + 6.0f, cMin.y + 19.0f), pctCol, pBuf);

            // Mini sparkline on right side of card
            detail::drawMiniSparkline(dl, ImVec2(cMax.x - 42.0f, cMin.y + 6.0f),
                                      ImVec2(cMax.x - 6.0f, cMax.y - 6.0f), *item, pctCol);

            // Highlighted connector ribbon from the stock's trajectory end to its card
            if (state.showConnectors && isHighlighted) {
                for (const auto& line : lines) {
                    if (line.entry == item && !line.pts.empty()) {
                        detail::drawBezierRibbon(dl, line.pts.back(),
                                                 ImVec2(cMin.x, 0.5f * (cMin.y + cMax.y)),
                                                 bullish ? IM_COL32(64, 240, 170, 210) : IM_COL32(252, 96, 112, 210),
                                                 1.8f);
                        break;
                    }
                }
            }
        }

        // Right-hand Detail Panels (2 stacked): slot 0 shows active/pinned stock if matching side, else top mover
        const float detailX = zMin.x + pad + gridW + 8.0f;
        const float stackGap = 6.0f;
        const float stackH = (innerH - stackGap) * 0.5f;

        std::vector<const OrderFlowQuoteEntry*> detailItems;
        if (!activeSymbol.empty()) {
            for (const auto* it : list) {
                if (it->symbol == activeSymbol) {
                    detailItems.push_back(it);
                    break;
                }
            }
        }
        for (const auto* it : list) {
            if (detailItems.size() >= 2) break;
            if (std::find(detailItems.begin(), detailItems.end(), it) == detailItems.end()) {
                detailItems.push_back(it);
            }
        }

        for (std::size_t k = 0; k < detailItems.size(); ++k) {
            const auto* item = detailItems[k];
            const float sy0 = zMin.y + pad + static_cast<float>(k) * (stackH + stackGap);
            const ImVec2 dMin(detailX, sy0), dMax(detailX + detailW, sy0 + stackH);
            bool openChart = false;
            const bool isHighlighted = (!activeSymbol.empty() && item->symbol == activeSymbol);
            detail::drawDetailCard(dl, dMin, dMax, *item, bullish, isHighlighted, false, openChart);
            if (openChart) openChartInstrumentIdx = static_cast<int>(item->instrumentIndex);
        }
    };

    drawZone(true, bullishList, bodyTop);
    drawZone(false, bearishList, bodyTop + zoneH + zoneGap);

    if (anyCardHovered) {
        state.hoveredSymbol = nextHoveredFromCards;
    } else if (!mouseInChart) {
        state.hoveredSymbol.clear();
    }

    ImGui::EndChild();
}

} // namespace vc::ui
