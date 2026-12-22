#include "ui/tools/OptionHeatmapWindow.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <imgui.h>

#include "charts/Chart.h"
#include "ui/tools/OptionIndexChoices.h"
#include "data/Instrument.h"
#include "utils/TimeUtils.h"

namespace vc {
namespace {
enum class Metric { Gex, Dex, Vex, Vanna, Charm, Tex, Rex, Oi, Iv };
struct MetricSpec { const char* shortName; const char* name; Metric metric; };
constexpr std::array<MetricSpec, 9> kMetrics{{
    {"GEX", "Gamma Exposure", Metric::Gex}, {"DEX", "Delta Exposure", Metric::Dex},
    {"VEX", "Vega Exposure", Metric::Vex}, {"VAN", "Vanna Exposure", Metric::Vanna},
    {"CHX", "Charm Exposure", Metric::Charm}, {"TEX", "Theta Exposure", Metric::Tex},
    {"REX", "Rho Exposure", Metric::Rex}, {"OI", "Open Interest", Metric::Oi},
    {"IV", "Implied Volatility", Metric::Iv}
}};
constexpr double kNsPerSecond = 1'000'000'000.0;
constexpr double kNsPerDay = 86'400.0 * kNsPerSecond;
constexpr double kNsPerYear = 365.0 * kNsPerDay;
constexpr int kIndiaOffsetMinutes = 330;

std::string expiryText(TimestampNs value) {
    using namespace std::chrono;
    const year_month_day date{floor<days>(sys_time<nanoseconds>{nanoseconds{value}})};
    char out[24];
    std::snprintf(out, sizeof(out), "%02u %s", unsigned(date.day()),
        ("Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec" + (unsigned(date.month()) - 1u) * 4u));
    return out;
}

double modelGreek(const OptionContractQuote& quote, double spot, TimestampNs now, Metric metric) {
    if (!quote.impliedVolatility || *quote.impliedVolatility <= 0.0 || spot <= 0.0 ||
        quote.contract.strikePrice <= 0.0 || quote.contract.expiry <= 0) return 0.0;
    const double sigma = *quote.impliedVolatility / 100.0;
    const double remaining = std::max<double>(double(quote.contract.expiry - now), 60.0 * kNsPerSecond);
    const double years = remaining / kNsPerYear;
    const double rootT = std::sqrt(years);
    const double logMoneyness = std::log(spot / quote.contract.strikePrice);
    const double d1 = (logMoneyness + 0.5 * sigma * sigma * years) / (sigma * rootT);
    const double d2 = d1 - sigma * rootT;
    const double density = std::exp(-0.5 * d1 * d1) / 2.5066282746310002;
    if (metric == Metric::Vanna) return -density * d2 / sigma * 0.01;
    if (metric == Metric::Charm)
        return density * (logMoneyness - 0.5 * sigma * sigma * years) / (2.0 * sigma * years * rootT * 365.0);
    return 0.0;
}

std::optional<double> metricValue(const OptionContractQuote* call, const OptionContractQuote* put,
                                  Metric metric, int side, bool callPositive, double spot, TimestampNs now) {
    double total = 0.0, weightSum = 0.0, ivSum = 0.0;
    bool hasValue = false;
    const OptionContractQuote* quotes[] = {call, put};
    for (const auto* quote : quotes) {
        if (!quote || (side == 1 && quote->contract.right != OptionRight::Call) ||
            (side == 2 && quote->contract.right != OptionRight::Put)) continue;
        if (metric == Metric::Oi) {
            if (quote->openInterest) { total += *quote->openInterest; hasValue = true; }
            continue;
        }
        if (metric == Metric::Iv) {
            if (quote->impliedVolatility) {
                const double weight = quote->openInterest.value_or(1.0);
                ivSum += *quote->impliedVolatility * weight; weightSum += weight; hasValue = true;
            }
            continue;
        }
        if (!quote->openInterest) continue;
        double greek = 0.0;
        switch (metric) {
        case Metric::Gex: if (!quote->gamma) continue; greek = *quote->gamma * spot * 0.01; break;
        case Metric::Dex: if (!quote->delta) continue; greek = *quote->delta; break;
        case Metric::Vex: if (!quote->vega) continue; greek = *quote->vega; break;
        case Metric::Tex: if (!quote->theta) continue; greek = *quote->theta; break;
        case Metric::Rex: if (!quote->rho) continue; greek = *quote->rho; break;
        case Metric::Vanna: case Metric::Charm: greek = modelGreek(*quote, spot, now, metric); break;
        case Metric::Oi: case Metric::Iv: break;
        }
        const double sign = (quote->contract.right == OptionRight::Call) == callPositive ? 1.0 : -1.0;
        const double spotFactor = metric == Metric::Tex ? 1.0 : spot;
        total += greek * *quote->openInterest * 100.0 * spotFactor * sign;
        hasValue = true;
    }
    if (metric == Metric::Iv) return weightSum > 0.0 ? std::optional<double>{ivSum / weightSum} : std::nullopt;
    return hasValue ? std::optional<double>{total} : std::nullopt;
}

std::string compact(double value, bool percent = false) {
    if (percent) { char text[32]; std::snprintf(text, sizeof(text), "%.1f%%", value); return text; }
    const double magnitude = std::abs(value);
    const char* suffix = ""; double scaled = value;
    if (magnitude >= 1e12) { scaled /= 1e12; suffix = "T"; }
    else if (magnitude >= 1e9) { scaled /= 1e9; suffix = "B"; }
    else if (magnitude >= 1e6) { scaled /= 1e6; suffix = "M"; }
    else if (magnitude >= 1e3) { scaled /= 1e3; suffix = "K"; }
    char text[40]; std::snprintf(text, sizeof(text), "%+.2f%s", scaled, suffix); return text;
}

ImU32 cellColor(double value, double maxAbs) {
    const double intensity = maxAbs > 0.0 ? std::sqrt(std::clamp(std::abs(value) / maxAbs, 0.0, 1.0)) : 0.0;
    const auto mix = [intensity](int from, int to) { return static_cast<int>(from + (to - from) * intensity); };
    if (value >= 0.0) return IM_COL32(mix(12, 18), mix(30, 184), mix(25, 112), 255);
    return IM_COL32(mix(32, 228), mix(10, 38), mix(27, 152), 255);
}
}

void OptionHeatmapWindow::draw(Chart& chart, const InstrumentCatalog& instruments, bool& open,
                               const Rect* embeddedBounds, std::string_view embeddedId) {
    constexpr std::uint64_t demandId = (std::uint64_t{3} << 60);
    if (!open) { chart.setOptionChainToolDemand(demandId | m_instanceId, false, chart.activeInstrument()); return; }
    const bool embedded = embeddedBounds != nullptr;
    if (embedded) {
        ImGui::SetNextWindowPos({float(embeddedBounds->x), float(embeddedBounds->y)}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({float(embeddedBounds->w), float(embeddedBounds->h)}, ImGuiCond_Always);
    } else ImGui::SetNextWindowSize({1180.0f, 740.0f}, ImGuiCond_FirstUseEver);
    std::string windowId = "Option Heatmap###option_heatmap_" + std::to_string(m_instanceId);
    if (embedded && !embeddedId.empty()) windowId += "_" + std::string(embeddedId);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;
    if (embedded) flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
    if (!ImGui::Begin(windowId.c_str(), embedded ? nullptr : &open, flags)) { ImGui::End(); return; }

    const auto indexChoices = optionIndexChoices(instruments);
    const Instrument* initial = nullptr;
    for (const auto& choice : indexChoices) {
        const auto& item = *choice.instrument;
        if (item.cacheKey() == m_underlyingKey) initial = &item;
        if (!initial) initial = &item;
    }
    if (m_underlyingKey.empty() && initial) { m_underlyingKey = initial->cacheKey(); m_symbol = initial->symbol; }
    if (initial) chart.setOptionChainToolDemand(demandId | m_instanceId, true, *initial);

    const float toolbarHeight = ImGui::GetFrameHeight() + ImGui::GetStyle().ScrollbarSize +
        ImGui::GetStyle().WindowPadding.y * 2.0f + 4.0f;
    ImGui::BeginChild("##heatmap_toolbar", {0.0f, toolbarHeight}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::TextUnformatted("Underlying"); ImGui::SameLine(0,4); ImGui::SetNextItemWidth(125.0f);
    const char* currentSymbol = m_symbol.empty() ? "Select index" : m_symbol.c_str();
    if (ImGui::BeginCombo("##heatmap_underlying", currentSymbol)) {
        for (const auto& choice : indexChoices) {
            const auto& item = *choice.instrument;
            const std::string label = choice.label;
            if (ImGui::Selectable(label.c_str(), item.cacheKey() == m_underlyingKey)) {
                m_underlyingKey = item.cacheKey(); m_symbol = item.symbol;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0,12);
    ImGui::TextUnformatted("Side"); ImGui::SameLine(0,4); ImGui::SetNextItemWidth(95.0f);
    static constexpr const char* sides[] = {"Calls + Puts", "Calls", "Puts"};
    ImGui::Combo("##heatmap_side", &m_side, sides, 3);
    ImGui::SameLine(0,12);
    ImGui::TextUnformatted("Dealer sign"); ImGui::SameLine(0,4); ImGui::SetNextItemWidth(130.0f);
    static constexpr const char* signConventions[] = {"Call + / Put -", "Call - / Put +"};
    ImGui::Combo("##heatmap_sign", &m_signConvention, signConventions, 2);
    ImGui::SameLine(0,12);
    ImGui::TextUnformatted("Strikes"); ImGui::SameLine(0,4); ImGui::SetNextItemWidth(100.0f);
    ImGui::InputInt("##heatmap_strike_count", &m_strikeCount, 1, 5);
    if (ImGui::IsItemDeactivatedAfterEdit()) m_strikeCount = std::clamp(m_strikeCount, 10, 50);
    m_strikeCount = std::max(1, m_strikeCount);
    ImGui::SameLine(0,12);
    ImGui::TextUnformatted("Expiries"); ImGui::SameLine(0,4); ImGui::SetNextItemWidth(90.0f);

    const auto expiries = chart.optionExpiries(m_underlyingKey);
    const int maxExpiries = std::max(1, static_cast<int>(expiries.size()));
    ImGui::InputInt("##heatmap_expiry_count", &m_expiryCount, 1, 1);
    if (ImGui::IsItemDeactivatedAfterEdit()) m_expiryCount = std::clamp(m_expiryCount, 1, std::min(5, maxExpiries));
    m_expiryCount = std::clamp(m_expiryCount, 1, 5);
    ImGui::SameLine(0,14);
    const auto selectedMetric = kMetrics[static_cast<std::size_t>(m_metric)].metric;
    ImGui::TextColored(ImVec4{0.45f,0.78f,0.96f,1.0f}, "%s", kMetrics[static_cast<std::size_t>(m_metric)].name);
    ImGui::EndChild();
    ImGui::Separator();

    const double spot = chart.optionSpot(m_underlyingKey).value_or(0.0);
    const TimestampNs now = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto allQuotes = chart.optionChainSnapshot(m_underlyingKey);
    std::vector<TimestampNs> columns = expiries;
    if (columns.size() > static_cast<std::size_t>(m_expiryCount)) columns.resize(static_cast<std::size_t>(m_expiryCount));
    std::vector<double> strikes;
    for (const auto& quote : allQuotes) if (std::find(columns.begin(), columns.end(), quote.contract.expiry) != columns.end())
        strikes.push_back(quote.contract.strikePrice);
    std::sort(strikes.begin(), strikes.end());
    strikes.erase(std::unique(strikes.begin(), strikes.end()), strikes.end());
    if (spot > 0.0 && strikes.size() > static_cast<std::size_t>(m_strikeCount)) {
        auto atm = std::lower_bound(strikes.begin(), strikes.end(), spot);
        const auto center = static_cast<std::ptrdiff_t>(std::distance(strikes.begin(), atm));
        const auto half = static_cast<std::ptrdiff_t>(m_strikeCount / 2);
        auto begin = std::clamp<std::ptrdiff_t>(center - half, 0, static_cast<std::ptrdiff_t>(strikes.size() - m_strikeCount));
        strikes = std::vector<double>(strikes.begin() + begin, strikes.begin() + begin + m_strikeCount);
    } else if (strikes.size() > static_cast<std::size_t>(m_strikeCount)) {
        strikes.resize(static_cast<std::size_t>(m_strikeCount));
    }

    std::vector<std::vector<std::optional<double>>> matrix(strikes.size(),
        std::vector<std::optional<double>>(columns.size()));
    double maxAbs = 0.0;
    for (std::size_t row=0;row<strikes.size();++row) {
        for (std::size_t col=0;col<columns.size();++col) {
            const OptionContractQuote* call = nullptr; const OptionContractQuote* put = nullptr;
            for (const auto& quote : allQuotes) {
                if (quote.contract.expiry != columns[col] || quote.contract.strikePrice != strikes[row]) continue;
                (quote.contract.right == OptionRight::Call ? call : put) = &quote;
            }
            matrix[row][col] = metricValue(call, put, selectedMetric, m_side,
                m_signConvention == 0, spot, now);
            if (matrix[row][col]) maxAbs = std::max(maxAbs, std::abs(*matrix[row][col]));
        }
    }

    ImGui::BeginChild("##heatmap_body", {0.0f, 0.0f}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const float statusHeight = (spot <= 0.0 || allQuotes.empty() ? ImGui::GetTextLineHeightWithSpacing() : 0.0f) +
        (selectedMetric == Metric::Vanna || selectedMetric == Metric::Charm ? ImGui::GetTextLineHeightWithSpacing() : 0.0f);
    const float availableHeight = std::max(1.0f, ImGui::GetContentRegionAvail().y - statusHeight);
    const float railWidth = 84.0f, profileWidth = 270.0f, spacing = 7.0f;
    const float centerWidth = std::max(180.0f,
        ImGui::GetContentRegionAvail().x - railWidth - profileWidth - 2.0f * spacing);
    const float columnCount = static_cast<float>(columns.size());
    const float tablePadding = 2.0f * ImGui::GetStyle().CellPadding.x * (columnCount + 1.0f);
    const float tableViewport = std::max(1.0f, centerWidth - ImGui::GetStyle().ScrollbarSize - 4.0f);
    const float expiryColumnWidth = std::max(116.0f,
        (tableViewport - 74.0f - tablePadding) / std::max(1.0f, columnCount));
    const float tableWidth = std::max(tableViewport, 74.0f + columnCount * expiryColumnWidth + tablePadding);
    ImGui::BeginChild("##heatmap_metric_rail", {railWidth, availableHeight}, ImGuiChildFlags_Borders);
    for (std::size_t i=0;i<kMetrics.size();++i) {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(kMetrics[i].shortName, m_metric == static_cast<int>(i), 0, {railWidth-10.0f, 26.0f}))
            m_metric = static_cast<int>(i);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kMetrics[i].name);
        ImGui::PopID();
    }
    ImGui::EndChild(); ImGui::SameLine(0,spacing);

    ImGui::BeginChild("##heatmap_matrix", {centerWidth, availableHeight}, ImGuiChildFlags_Borders);
    if (ImGui::BeginTable("##heatmap_grid", static_cast<int>(columns.size()+1),
            ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_RowBg |
            ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit,
            {0.0f,0.0f}, tableWidth)) {
        ImGui::TableSetupScrollFreeze(1,1);
        ImGui::TableSetupColumn("Strike", ImGuiTableColumnFlags_WidthFixed, 74.0f);
        for (const auto expiry : columns) {
            const auto text = expiryText(expiry);
            ImGui::TableSetupColumn(text.c_str(), ImGuiTableColumnFlags_WidthFixed, expiryColumnWidth);
        }
        ImGui::TableHeadersRow();
        const float rowHeight = strikes.empty() ? 0.0f : std::max(ImGui::GetTextLineHeightWithSpacing(),
            (availableHeight - ImGui::GetFrameHeightWithSpacing() * 2.0f) / static_cast<float>(strikes.size()));
        for (std::size_t row=0;row<strikes.size();++row) {
            ImGui::TableNextRow(ImGuiTableRowFlags_None, rowHeight);
            ImGui::TableNextColumn();
            ImGui::Text("%.2f", strikes[row]);
            for (std::size_t col=0;col<columns.size();++col) {
                ImGui::TableNextColumn();
                const auto& value = matrix[row][col];
                if (value) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, cellColor(*value, maxAbs));
                    const bool ivMetric = selectedMetric == Metric::Iv;
                    const std::string text = compact(*value, ivMetric);
                    ImGui::TextUnformatted(text.c_str());
                    if (ImGui::IsItemHovered()) {
                        const auto expiryName = expiryText(columns[col]);
                        ImGui::SetTooltip("%s %.2f\n%s\n%s: %.8g", m_symbol.c_str(), strikes[row],
                            expiryName.c_str(), kMetrics[static_cast<std::size_t>(m_metric)].name, *value);
                    }
                } else ImGui::TextDisabled("·");
            }
        }
        ImGui::EndTable();
    }
    ImGui::EndChild(); ImGui::SameLine(0,spacing);

    ImGui::BeginChild("##heatmap_profile", {profileWidth, availableHeight}, ImGuiChildFlags_Borders);
    ImGui::TextUnformatted("BY STRIKE");
    if (!strikes.empty()) {
        std::vector<double> totals(strikes.size(), 0.0);
        double profileMax = 0.0;
        for (std::size_t row=0;row<strikes.size();++row) {
            std::size_t present = 0;
            for (const auto& value : matrix[row]) if (value) { totals[row] += *value; ++present; }
            if (selectedMetric == Metric::Iv && present > 0) totals[row] /= static_cast<double>(present);
            profileMax = std::max(profileMax, std::abs(totals[row]));
        }
        const float rowHeight = std::max(ImGui::GetTextLineHeightWithSpacing(),
            (availableHeight - ImGui::GetFrameHeightWithSpacing() * 2.0f) / static_cast<float>(strikes.size()));
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float mid = origin.x + 103.0f;
        draw->AddLine({mid,origin.y},{mid,origin.y+rowHeight*static_cast<float>(strikes.size())},IM_COL32(100,105,115,255));
        for (std::size_t row=0;row<strikes.size();++row) {
            const float y = origin.y + rowHeight * static_cast<float>(row);
            const float length = profileMax > 0.0 ? std::abs(totals[row]) / profileMax * 34.0f : 0.0f;
            const ImU32 color = totals[row] >= 0.0 ? IM_COL32(26,174,111,255) : IM_COL32(221,42,139,255);
            const float x0 = totals[row] >= 0.0 ? mid : mid-length;
            draw->AddRectFilled({x0,y+2.0f},{x0+length,y+rowHeight-2.0f},color);
            char text[36]; const std::string value = compact(totals[row], selectedMetric == Metric::Iv);
            std::snprintf(text,sizeof(text),"%.0f",strikes[row]);
            draw->AddText({origin.x+2.0f,y+2.0f},IM_COL32(190,194,202,255),text);
            const float valueX = origin.x + 142.0f;
            draw->AddText({valueX,y+2.0f},IM_COL32(220,224,232,255),value.c_str());
        }
        ImGui::Dummy({profileWidth,rowHeight*static_cast<float>(strikes.size())});
    }
    ImGui::EndChild();

    if (spot <= 0.0) ImGui::TextDisabled("Waiting for broker spot data.");
    else if (allQuotes.empty()) ImGui::TextDisabled("Waiting for option chain updates from the broker.");
    if (selectedMetric == Metric::Vanna || selectedMetric == Metric::Charm)
        ImGui::TextDisabled("Vanna / Charm use Black-Scholes with zero rates and dividends.");
    ImGui::EndChild();
    ImGui::End();
}
}
