#include "ui/tools/OptionsFlowWindow.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include <imgui.h>

#include "charts/Chart.h"
#include "ui/tools/OptionIndexChoices.h"
#include "utils/TimeUtils.h"

namespace vc {
namespace {
constexpr ImU32 kPanel = IM_COL32(17, 20, 25, 255);
constexpr ImU32 kPanelRaised = IM_COL32(22, 26, 32, 255);
constexpr ImU32 kGrid = IM_COL32(48, 54, 63, 190);
constexpr ImU32 kText = IM_COL32(222, 228, 236, 255);
constexpr ImU32 kMuted = IM_COL32(133, 143, 157, 255);
constexpr ImU32 kGreen = IM_COL32(46, 216, 143, 255);
constexpr ImU32 kRed = IM_COL32(235, 75, 78, 255);
constexpr ImU32 kBlue = IM_COL32(83, 161, 245, 255);
constexpr ImU32 kGold = IM_COL32(235, 190, 91, 255);

std::string clockText(TimestampNs timestamp, int offsetMinutes)
{
    return timeutil::formatTime(timestamp, offsetMinutes);
}

std::string money(double value)
{
    const double magnitude = std::abs(value);
    double scale = 1.0;
    const char* suffix = "";
    if (magnitude >= 1e9) { scale = 1e9; suffix = "B"; }
    else if (magnitude >= 1e6) { scale = 1e6; suffix = "M"; }
    else if (magnitude >= 1e3) { scale = 1e3; suffix = "K"; }
    char text[40];
    std::snprintf(text, sizeof(text), "%+.2f%s", value / scale, suffix);
    return text;
}

const char* skewLabel(double skew)
{
    if (skew > 0.08) return "CALL SKEWED";
    if (skew < -0.08) return "PUT SKEWED";
    return "BALANCED";
}

void metricCard(const char* id, const char* label, const std::string& value,
                const char* detail, ImU32 accent, float width, float height)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, {width, height});
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, {pos.x + width, pos.y + height}, kPanelRaised, 6.0f);
    draw->AddRectFilled({pos.x, pos.y + 6.0f}, {pos.x + 3.0f, pos.y + height - 6.0f}, accent, 2.0f);
    draw->AddText({pos.x + 12.0f, pos.y + 8.0f}, kMuted, label);
    draw->AddText({pos.x + 12.0f, pos.y + 27.0f}, accent, value.c_str());
    draw->AddText({pos.x + 12.0f, pos.y + height - ImGui::GetTextLineHeight() - 7.0f}, kMuted, detail);
}

void sectionTitle(const char* title, const char* subtitle = nullptr)
{
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kText), "%s", title);
    if (subtitle) {
        ImGui::SameLine();
        ImGui::TextDisabled("· %s", subtitle);
    }
}

void drawPlot(const OptionFlowSummary& summary, float width, float height, int offsetMinutes)
{
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##flow_plot", {width, height});
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 a{origin.x + 47.0f, origin.y + 27.0f};
    const ImVec2 b{origin.x + width - 8.0f, origin.y + height - 25.0f};
    const float plotWidth = std::max(1.0f, b.x - a.x);
    const float plotHeight = std::max(1.0f, b.y - a.y);
    draw->AddRectFilled(origin, {origin.x + width, origin.y + height}, kPanel, 5.0f);
    float legendX = origin.x + 12.0f;
    const float legendY = origin.y + 8.0f;
    const auto legend = [&](const char* label, ImU32 color) {
        draw->AddLine({legendX, legendY + 5.0f}, {legendX + 11.0f, legendY + 5.0f}, color, 2.0f);
        legendX += 15.0f;
        draw->AddText({legendX, legendY - 1.0f}, kMuted, label);
        legendX += ImGui::CalcTextSize(label).x + 11.0f;
    };
    legend("Calls", kGreen); legend("Puts", kRed); legend("Net", kBlue);
    legend("Price", IM_COL32(145, 151, 164, 205));
    if (std::any_of(summary.buckets.begin(), summary.buckets.end(), [](const auto& bucket) { return bucket.divergence; })) {
        draw->AddCircleFilled({legendX + 3.0f, legendY + 5.0f}, 3.0f, kGold);
        draw->AddText({legendX + 10.0f, legendY - 1.0f}, kMuted, "Divergence");
    }

    double maxAbs = 1.0;
    for (const auto& bucket : summary.buckets)
        maxAbs = std::max({maxAbs, std::abs(bucket.cumulativeCalls),
                           std::abs(bucket.cumulativePuts), std::abs(bucket.netDrift)});
    const float zeroY = a.y + plotHeight * 0.5f;
    for (int row = 0; row <= 4; ++row) {
        const float y = a.y + plotHeight * static_cast<float>(row) / 4.0f;
        draw->AddLine({a.x, y}, {b.x, y}, kGrid);
        const double label = maxAbs * (1.0 - row * 0.5);
        char value[24];
        std::snprintf(value, sizeof(value), "%s", money(label).c_str());
        draw->AddText({origin.x + 5.0f, y - ImGui::GetTextLineHeight() * 0.5f}, kMuted, value);
    }
    draw->AddLine({a.x, zeroY}, {b.x, zeroY}, IM_COL32(95, 105, 116, 210), 1.2f);

    const std::size_t count = summary.buckets.size();
    const auto pointX = [&](std::size_t i) {
        return a.x + plotWidth * (count > 1 ? static_cast<float>(i) / static_cast<float>(count - 1) : 0.5f);
    };
    const auto pointY = [&](double value) {
        return zeroY - static_cast<float>(value / maxAbs) * plotHeight * 0.43f;
    };
    auto series = [&](auto valueAt, ImU32 color, ImU32 fill, float thickness) {
        if (count < 2) return;
        for (std::size_t i = 1; i < count; ++i) {
            const ImVec2 p0{pointX(i - 1), pointY(valueAt(summary.buckets[i - 1]))};
            const ImVec2 p1{pointX(i), pointY(valueAt(summary.buckets[i]))};
            if (fill != 0) {
                draw->AddQuadFilled(p0, p1, {p1.x, zeroY}, {p0.x, zeroY}, fill);
            }
            draw->AddLine(p0, p1, color, thickness);
        }
    };
    series([](const auto& bucket) { return bucket.cumulativeCalls; }, kGreen,
           IM_COL32(35, 207, 135, 14), 1.8f);
    series([](const auto& bucket) { return bucket.cumulativePuts; }, kRed,
           IM_COL32(226, 57, 65, 18), 1.8f);
    series([](const auto& bucket) { return bucket.netDrift; }, kBlue, 0, 2.2f);

    double firstPrice = 0.0, minPrice = 0.0, maxPrice = 0.0;
    for (const auto& bucket : summary.buckets) if (bucket.hasUnderlyingPrice) {
        if (firstPrice == 0.0) firstPrice = bucket.underlyingPrice;
        minPrice = minPrice == 0.0 ? bucket.underlyingPrice : std::min(minPrice, bucket.underlyingPrice);
        maxPrice = std::max(maxPrice, bucket.underlyingPrice);
    }
    if (firstPrice > 0.0 && maxPrice > minPrice) {
        const double priceScale = maxAbs * 0.80 / (maxPrice - minPrice);
        series([=](const auto& bucket) {
            return bucket.hasUnderlyingPrice ? (bucket.underlyingPrice - firstPrice) * priceScale : 0.0;
        }, IM_COL32(145, 151, 164, 205), 0, 1.2f);
    }

    for (std::size_t i = 0; i < count; ++i) if (summary.buckets[i].divergence) {
        const float x = pointX(i);
        draw->AddCircleFilled({x, a.y + 8.0f}, 3.5f, kGold);
    }
    if (count < 2) {
        const char* empty = "Waiting for option trade prints";
        const ImVec2 size = ImGui::CalcTextSize(empty);
        draw->AddText({a.x + (plotWidth - size.x) * 0.5f, zeroY - size.y * 0.5f}, kMuted, empty);
    } else {
        draw->AddText({a.x, b.y + 5.0f}, kMuted, clockText(summary.buckets.front().start, offsetMinutes).c_str());
        const auto middle = count / 2;
        draw->AddText({a.x + plotWidth * 0.5f - 24.0f, b.y + 5.0f}, kMuted,
                      clockText(summary.buckets[middle].start, offsetMinutes).c_str());
        const auto& last = summary.buckets.back();
        draw->AddText({b.x - 55.0f, b.y + 5.0f}, kMuted, clockText(last.start, offsetMinutes).c_str());
    }

}

void drawBucketTable(const OptionFlowSummary& summary, float height, int offsetMinutes)
{
    if (!ImGui::BeginTable("##flow_buckets", 5,
            ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
            ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, {0.0f, height})) return;
    ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthStretch, 1.05f);
    ImGui::TableSetupColumn("Call Δ", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Put Δ", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Net drift", ImGuiTableColumnFlags_WidthStretch, 1.1f);
    ImGui::TableSetupColumn("Skew / signal", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableHeadersRow();
    for (auto it = summary.buckets.rbegin(); it != summary.buckets.rend(); ++it) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted(clockText(it->start, offsetMinutes).c_str());
        ImGui::TableNextColumn(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kGreen), "%s", money(it->callDelta).c_str());
        ImGui::TableNextColumn(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kRed), "%s", money(it->putDelta).c_str());
        ImGui::TableNextColumn(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kBlue), "%s", money(it->netDrift).c_str());
        ImGui::TableNextColumn();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(it->divergence ? kGold : kMuted),
                           "%.2f%s", it->skew, it->divergence ? "  DIVERGENCE" : "");
    }
    ImGui::EndTable();
}

void classificationRow(const char* label, std::size_t value, std::size_t total, ImU32 color)
{
    ImGui::TextDisabled("%s", label);
    ImGui::SameLine();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kText), "%zu", value);
    const float fraction = total ? static_cast<float>(value) / static_cast<float>(total) : 0.0f;
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImGui::ColorConvertU32ToFloat4(color));
    ImGui::ProgressBar(fraction, {-1.0f, 5.0f}, "");
    ImGui::PopStyleColor();
}
}

void OptionsFlowWindow::draw(Chart& chart, bool& open, const Rect* bounds, int timezoneOffsetMinutes,
                             std::string_view embeddedId)
{
    constexpr std::uint64_t demandId = (std::uint64_t{4} << 60);
    if (!open) { chart.setOptionChainToolDemand(demandId | m_instanceId, false, chart.activeInstrument()); return; }
    const bool embedded = bounds != nullptr;
    if (embedded) {
        ImGui::SetNextWindowPos({static_cast<float>(bounds->x), static_cast<float>(bounds->y)}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({static_cast<float>(bounds->w), static_cast<float>(bounds->h)}, ImGuiCond_Always);
    } else ImGui::SetNextWindowSize({1120.0f, 760.0f}, ImGuiCond_FirstUseEver);

    std::string id = "Options Flow###options_flow_" + std::to_string(m_instanceId);
    if (embedded && !embeddedId.empty()) id += "_" + std::string(embeddedId);
    const ImGuiWindowFlags flags = embedded
        ? ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings
        : ImGuiWindowFlags_NoCollapse;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12.0f, 10.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8.0f, 7.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(kPanel));
    ImGui::PushStyleColor(ImGuiCol_Border, {0.15f, 0.17f, 0.21f, 1.0f});
    if (!ImGui::Begin(id.c_str(), embedded ? nullptr : &open, flags)) {
        ImGui::End();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
        return;
    }

    const auto& indexList = chart.instruments().all();
    const auto indexChoices = optionIndexChoices(chart.instruments());
    const Instrument* initialIndex = nullptr;
    for (const auto& choice : indexChoices) {
        const auto& item = *choice.instrument;
        if (item.symbol == chart.config().symbol) { initialIndex = &item; break; }
        if (!initialIndex) initialIndex = &item;
    }
    if (!m_symbolsInitialized && !indexList.empty()) {
        if (initialIndex) m_selectedSymbols.push_back(initialIndex->symbol);
        m_symbolsInitialized = true;
    }
    const auto requested = std::find_if(indexChoices.begin(), indexChoices.end(), [&](const auto& choice) {
        return !m_selectedSymbols.empty() && choice.instrument->symbol == m_selectedSymbols.front();
    });
    if (requested != indexChoices.end())
        chart.setOptionChainToolDemand(demandId | m_instanceId, true, *requested->instrument);

    std::string selectedPreview;
    if (m_selectedSymbols.empty()) selectedPreview = "Select index";
    else if (m_selectedSymbols.size() == 1) selectedPreview = m_selectedSymbols.front();
    else selectedPreview = m_selectedSymbols.front() + " + " + std::to_string(m_selectedSymbols.size() - 1);

    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kText), "Net Drift");
    ImGui::SameLine(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kBlue), "%s", selectedPreview.c_str());
    ImGui::SameLine(); ImGui::TextDisabled("Intraday option premium flow");
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::TextColored({0.96f, 0.31f, 0.34f, 1.0f}, "●");
    ImGui::SameLine(0.0f, 3.0f); ImGui::TextDisabled("LIVE CAPTURE");
    if (ImGui::GetContentRegionAvail().x > 700.0f)
        ImGui::SameLine(ImGui::GetWindowWidth() - 325.0f);
    else
        ImGui::NewLine();
    ImGui::TextDisabled("INDEX / BASKET");
    ImGui::SameLine(0.0f, 5.0f);
    ImGui::SetNextItemWidth(170.0f);
    if (ImGui::BeginCombo("##flow_index_basket", selectedPreview.c_str())) {
        for (const auto& choice : indexChoices) {
            const auto& item = *choice.instrument;
            const bool selected = std::find(m_selectedSymbols.begin(), m_selectedSymbols.end(), item.symbol) != m_selectedSymbols.end();
            ImGui::PushID(item.cacheKey().c_str());
            bool checked = selected;
            if (ImGui::Checkbox(choice.label, &checked)) {
                if (checked) m_selectedSymbols.push_back(item.symbol);
                else std::erase(m_selectedSymbols, item.symbol);
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    const char* bucketLabels[] = {"1 min", "5 min", "15 min"};
    ImGui::SetNextItemWidth(82.0f);
    ImGui::Combo("##flow_bucket", &m_bucketMinutes, bucketLabels, 3);
    ImGui::Separator();

    auto trades = chart.recentOptionFlowTrades();
    const auto matchesScope = [&](const OptionFlowTrade& trade) {
        return std::find(m_selectedSymbols.begin(), m_selectedSymbols.end(), trade.underlying) != m_selectedSymbols.end();
    };
    std::erase_if(trades, [&](const OptionFlowTrade& trade) { return !matchesScope(trade); });
    const TimestampNs sessionOpen = trades.empty() ? 0 : std::min_element(trades.begin(), trades.end(),
        [](const auto& lhs, const auto& rhs) { return lhs.timestamp < rhs.timestamp; })->timestamp;
    constexpr TimestampNs bucketMinutes[] = {1, 5, 15};
    const auto summary = calculateOptionFlow(trades, sessionOpen,
        bucketMinutes[std::clamp(m_bucketMinutes, 0, 2)] * 60LL * 1'000'000'000LL);

    const float contentWidth = ImGui::GetContentRegionAvail().x;
    const float contentHeight = ImGui::GetContentRegionAvail().y;
    const bool wide = contentWidth >= 760.0f;
    const float sidebarWidth = wide ? std::clamp(contentWidth * 0.265f, 215.0f, 310.0f) : contentWidth;
    const float mainWidth = wide ? contentWidth - sidebarWidth - 9.0f : contentWidth;
    const float cardsHeight = wide ? 78.0f : 68.0f;
    const float plotHeight = wide ? std::clamp(contentHeight * 0.56f, 190.0f, 390.0f)
                                  : std::clamp(contentHeight * 0.43f, 150.0f, 300.0f);

    ImGui::BeginChild("##flow_main", {mainWidth, contentHeight}, ImGuiChildFlags_Borders);
    const float cardGap = 7.0f;
    const float cardWidth = (ImGui::GetContentRegionAvail().x - cardGap * 2.0f) / 3.0f;
    metricCard("##call_metric", "CALL FLOW", money(summary.cumulativeCalls), "cumulative net premium", kGreen, cardWidth, cardsHeight);
    ImGui::SameLine(0.0f, cardGap);
    metricCard("##put_metric", "PUT FLOW", money(summary.cumulativePuts), "cumulative net premium", kRed, cardWidth, cardsHeight);
    ImGui::SameLine(0.0f, cardGap);
    metricCard("##net_metric", "NET DRIFT", money(summary.netDrift), "calls minus puts", kBlue, cardWidth, cardsHeight);

    ImGui::Dummy({0.0f, 2.0f});
    sectionTitle("Premium flow", "cumulative from first captured print");
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 168.0f);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kMuted), "SKEW  ");
    ImGui::SameLine(0.0f, 2.0f);
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(summary.callPutSkew >= 0.0 ? kGreen : kRed),
                       "%+.2f", summary.callPutSkew);
    drawPlot(summary, ImGui::GetContentRegionAvail().x, plotHeight, timezoneOffsetMinutes);

    ImGui::Dummy({0.0f, 2.0f});
    sectionTitle("Bucket activity", "signed premium delta");
    const float tableHeight = std::max(100.0f, ImGui::GetContentRegionAvail().y - ImGui::GetTextLineHeightWithSpacing());
    drawBucketTable(summary, tableHeight, timezoneOffsetMinutes);
    ImGui::EndChild();

    if (wide) ImGui::SameLine(0.0f, 9.0f);
    ImGui::BeginChild("##flow_sidebar", {sidebarWidth, contentHeight}, ImGuiChildFlags_Borders);
    sectionTitle("FLOW SUMMARY");
    ImGui::Dummy({0.0f, 5.0f});
    ImGui::TextDisabled("NET PREMIUM DRIFT");
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kBlue), "%s", money(summary.netDrift).c_str());
    ImGui::Dummy({0.0f, 3.0f});
    ImGui::TextDisabled("FLOW SKEW");
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(summary.callPutSkew >= 0.0 ? kGreen : kRed),
                       "%s", skewLabel(summary.callPutSkew));
    ImGui::TextDisabled("Call / put share  %+.0f%% / %+.0f%%",
        (summary.callPutSkew + 1.0) * 50.0, (1.0 - summary.callPutSkew) * 50.0);
    ImGui::Dummy({0.0f, 5.0f});
    ImGui::Separator();
    ImGui::TextDisabled("CALL PREMIUM");
    ImGui::SameLine(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kGreen), "%s", money(summary.cumulativeCalls).c_str());
    ImGui::TextDisabled("PUT PREMIUM");
    ImGui::SameLine(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kRed), "%s", money(summary.cumulativePuts).c_str());
    ImGui::TextDisabled("BUCKETS  %zu", summary.buckets.size());
    ImGui::Dummy({0.0f, 8.0f});
    ImGui::Separator();
    sectionTitle("CLASSIFICATION");
    const std::size_t classified = summary.classifiedByQuote + summary.classifiedByTickRule +
        summary.classifiedByMidpoint + summary.unclassified;
    classificationRow("Quote touch", summary.classifiedByQuote, classified, kGreen);
    classificationRow("Tick rule", summary.classifiedByTickRule, classified, kBlue);
    classificationRow("Midpoint", summary.classifiedByMidpoint, classified, kGold);
    classificationRow("Unknown", summary.unclassified, classified, kRed);
    ImGui::Dummy({0.0f, 7.0f});
    ImGui::Separator();
    sectionTitle("DATA NOTES");
    ImGui::TextWrapped("Session starts at the first captured print. Only subscribed contracts are included; earlier trades are not backfilled.");
    ImGui::TextWrapped("Observed stream completeness depends on the broker. Quote touch is preferred, with tick and midpoint fallbacks.");
    if (ImGui::SmallButton("Classification assumptions")) ImGui::OpenPopup("##flow_assumptions");
    if (ImGui::BeginPopup("##flow_assumptions")) {
        ImGui::SetNextWindowSize({360.0f, 0.0f}, ImGuiCond_Appearing);
        ImGui::TextWrapped("%s", summary.assumptions.c_str());
        ImGui::EndPopup();
    }
    ImGui::EndChild();

    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}
}
