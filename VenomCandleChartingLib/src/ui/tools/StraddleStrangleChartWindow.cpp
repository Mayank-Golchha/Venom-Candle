#include "ui/tools/StraddleStrangleChartWindow.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#include <imgui.h>

#include "charts/Chart.h"
#include "ui/tools/OptionIndexChoices.h"
#include "data/Instrument.h"
#include "utils/TimeUtils.h"

namespace vc {
namespace {
constexpr int kIndiaOffsetMinutes = 330;

std::string expiryText(TimestampNs value) {
    using namespace std::chrono;
    const year_month_day date{floor<days>(sys_time<nanoseconds>{nanoseconds{value}})};
    char out[32];
    std::snprintf(out, sizeof(out), "%02u %02u %04d", unsigned(date.day()), unsigned(date.month()), int(date.year()));
    return out;
}

double priceField(const OptionPremiumBar& bar, int field) {
    switch (field) {
    case 0: return bar.open;
    case 1: return bar.high;
    case 2: return bar.low;
    default: return bar.close;
    }
}

std::vector<OptionPremiumBar> combinedBars(const std::vector<OptionPremiumBar>& calls,
                                           const std::vector<OptionPremiumBar>& puts) {
    std::vector<OptionPremiumBar> result;
    std::size_t callIndex = 0, putIndex = 0;
    while (callIndex < calls.size() && putIndex < puts.size()) {
        if (calls[callIndex].openTime < puts[putIndex].openTime) { ++callIndex; continue; }
        if (puts[putIndex].openTime < calls[callIndex].openTime) { ++putIndex; continue; }
        const auto& call = calls[callIndex++];
        const auto& put = puts[putIndex++];
        result.push_back({call.openTime, call.open + put.open, call.high + put.high,
                          call.low + put.low, call.close + put.close, 0.0});
    }
    return result;
}

void drawSeries(ImDrawList* draw, const std::vector<OptionPremiumBar>& points, ImU32 color, int field,
                TimestampNs first, TimestampNs last, float left, float top, float width, float height,
                double minY, double maxY) {
    if (points.size() < 2) return;
    ImVec2 previous{};
    bool havePrevious = false;
    for (const auto& point : points) {
        const float x = left + float(double(point.openTime - first) /
            double(std::max<TimestampNs>(1, last - first))) * width;
        const float y = top + height - float((priceField(point, field) - minY) /
            std::max(1e-12, maxY - minY)) * height;
        const ImVec2 current{x, y};
        if (havePrevious) draw->AddLine(previous, current, color, 2.0f);
        previous = current;
        havePrevious = true;
    }
}

void labeledCombo(const char* label, const char* id, const char* preview, float width,
                  const std::function<void()>& contents) {
    ImGui::TextUnformatted(label);
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, preview)) {
        contents();
        ImGui::EndCombo();
    }
}
}

void StraddleStrangleChartWindow::draw(Chart& chart, const InstrumentCatalog& instruments, bool& open,
                                       const Rect* embeddedBounds, std::string_view embeddedId) {
    constexpr std::uint64_t demandId = (std::uint64_t{1} << 60);
    if (!open) { chart.setOptionChainToolDemand(demandId | m_instanceId, false, chart.activeInstrument()); return; }
    const bool embedded = embeddedBounds != nullptr;
    if (embedded) {
        ImGui::SetNextWindowPos({float(embeddedBounds->x), float(embeddedBounds->y)}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({float(embeddedBounds->w), float(embeddedBounds->h)}, ImGuiCond_Always);
    } else ImGui::SetNextWindowSize({950, 570}, ImGuiCond_FirstUseEver);
    std::string id = "Straddle / Strangle Chart###straddle_chart_" + std::to_string(m_instanceId);
    if (embedded && !embeddedId.empty()) id += "_" + std::string(embeddedId);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;
    if (embedded) flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
    if (!ImGui::Begin(id.c_str(), embedded ? nullptr : &open, flags)) { ImGui::End(); return; }

    const auto indexChoices = optionIndexChoices(instruments);
    const Instrument* initial = nullptr;
    for (const auto& choice : indexChoices) {
        const auto& item = *choice.instrument;
        if (item.cacheKey() == m_underlyingKey) initial = &item;
        if (!initial) initial = &item;
    }
    if (m_underlyingKey.empty() && initial) { m_underlyingKey = initial->cacheKey(); m_symbol = initial->symbol; }
    if (initial) chart.setOptionChainToolDemand(demandId | m_instanceId, true, *initial);
    const char* symbolLabel = m_symbol.empty() ? "Select index" : m_symbol.c_str();
    labeledCombo("Index", "##straddle_index", symbolLabel, 110.0f, [&] {
        for (const auto& choice : indexChoices) {
            const auto& item = *choice.instrument;
            const bool selected = item.cacheKey() == m_underlyingKey;
            const std::string label = choice.label;
            if (ImGui::Selectable(label.c_str(), selected)) {
                m_underlyingKey = item.cacheKey(); m_symbol = item.symbol;
                m_expiry = 0; m_callStrike = m_putStrike = 0.0;
            }
        }
    });
    ImGui::SameLine(0.0f, 10.0f);

    const auto expiries = chart.optionExpiries(m_underlyingKey);
    if (m_expiry == 0 && !expiries.empty()) m_expiry = expiries.front();
    if (m_expiry && !std::binary_search(expiries.begin(), expiries.end(), m_expiry))
        m_expiry = expiries.empty() ? 0 : expiries.front();
    const std::string currentExpiry = m_expiry ? expiryText(m_expiry) : "Expiry";
    labeledCombo("Expiry", "##straddle_expiry", currentExpiry.c_str(), 84.0f, [&] {
        for (const auto expiry : expiries) {
            const std::string label = expiryText(expiry);
            if (ImGui::Selectable(label.c_str(), m_expiry == expiry)) {
                m_expiry = expiry; m_callStrike = m_putStrike = 0.0;
            }
        }
    });
    ImGui::SameLine(0.0f, 10.0f);

    const auto callStrikes = chart.optionStrikes(m_underlyingKey, m_expiry, OptionRight::Call);
    const auto putStrikes = chart.optionStrikes(m_underlyingKey, m_expiry, OptionRight::Put);
    const auto drawStrikePicker = [](const char* label, const char* id, const std::vector<double>& choices,
                                     double& selected, float width) {
        if (selected == 0.0 && !choices.empty()) selected = choices.front();
        char value[32];
        if (selected) std::snprintf(value, sizeof(value), "%.2f", selected);
        else std::snprintf(value, sizeof(value), "Strike");
        labeledCombo(label, id, value, width, [&] {
            for (double strike : choices) {
                char text[32]; std::snprintf(text, sizeof(text), "%.2f", strike);
                if (ImGui::Selectable(text, selected == strike)) selected = strike;
            }
        });
    };
    drawStrikePicker("Call", "##straddle_call_strike", callStrikes, m_callStrike, 76.0f);
    ImGui::SameLine(0.0f, 8.0f);
    drawStrikePicker("Put", "##straddle_put_strike", putStrikes, m_putStrike, 76.0f);
    ImGui::SameLine(0.0f, 10.0f);

    static constexpr const char* fields[] = {"Open", "High", "Low", "Close"};
    ImGui::TextUnformatted("Price");
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetNextItemWidth(78.0f);
    ImGui::Combo("##straddle_price_field", &m_priceField, fields, 4);
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::TextUnformatted("Combined");
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::Checkbox("##straddle_combined", &m_showCombined);
    ImGui::Separator();

    OptionContractKey call{m_underlyingKey, m_expiry, m_callStrike, OptionRight::Call};
    OptionContractKey put{m_underlyingKey, m_expiry, m_putStrike, OptionRight::Put};
    if (m_callStrike > 0.0 && (!m_requestedCall || !(*m_requestedCall == call))) {
        m_requestedCall = call; chart.requestOptionHistory(call);
    }
    if (m_putStrike > 0.0 && (!m_requestedPut || !(*m_requestedPut == put))) {
        m_requestedPut = put; chart.requestOptionHistory(put);
    }
    const auto calls = chart.optionPremiumHistory(call);
    const auto puts = chart.optionPremiumHistory(put);
    const auto combined = m_showCombined ? combinedBars(calls, puts) : std::vector<OptionPremiumBar>{};
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float left = start.x + 72.0f;
    const float top = start.y + 14.0f;
    const float width = std::max(0.0f, avail.x - 88.0f);
    const float height = std::max(0.0f, avail.y - 62.0f);

    double minY = std::numeric_limits<double>::max();
    double maxY = std::numeric_limits<double>::lowest();
    TimestampNs first = std::numeric_limits<TimestampNs>::max();
    TimestampNs last = std::numeric_limits<TimestampNs>::lowest();
    const auto scan = [&](const std::vector<OptionPremiumBar>& series) {
        for (const auto& bar : series) {
            const double value = priceField(bar, m_priceField);
            minY = std::min(minY, value); maxY = std::max(maxY, value);
            first = std::min(first, bar.openTime); last = std::max(last, bar.openTime);
        }
    };
    scan(calls); scan(puts); if (m_showCombined) scan(combined);

    if (minY <= maxY && width > 0.0f && height > 0.0f) {
        const double pad = std::max(0.1, (maxY - minY) * 0.08);
        // Option premiums and their combined value cannot be negative. Keep
        // the price axis anchored at zero instead of letting visual padding
        // imply a negative premium on wide ranges.
        minY = std::max(0.0, minY - pad);
        maxY += pad;
        draw->AddRectFilled({left, top}, {left + width, top + height}, IM_COL32(19, 20, 23, 255));
        draw->AddRect({left, top}, {left + width, top + height}, IM_COL32(60, 64, 72, 255));

        constexpr int divisions = 5;
        char label[48];
        for (int i = 0; i <= divisions; ++i) {
            const float ratio = float(i) / divisions;
            const float y = top + height * ratio;
            draw->AddLine({left, y}, {left + width, y}, IM_COL32(47, 50, 56, 255));
            const double value = maxY - (maxY - minY) * ratio;
            std::snprintf(label, sizeof(label), "%.2f", value);
            const ImVec2 size = ImGui::CalcTextSize(label);
            draw->AddText({left - size.x - 9.0f, y - size.y * 0.5f}, IM_COL32(170, 176, 186, 255), label);
        }
        for (int i = 0; i <= divisions; ++i) {
            const float ratio = float(i) / divisions;
            const float x = left + width * ratio;
            draw->AddLine({x, top}, {x, top + height}, IM_COL32(39, 42, 48, 255));
            const auto timestamp = first + static_cast<TimestampNs>(double(last - first) * ratio);
            const auto text = timeutil::formatAxisLabel(timestamp, last - first, kIndiaOffsetMinutes);
            const ImVec2 size = ImGui::CalcTextSize(text.c_str());
            draw->AddText({x - size.x * 0.5f, top + height + 7.0f}, IM_COL32(170, 176, 186, 255), text.c_str());
        }
        draw->AddText({start.x + 2.0f, top + 2.0f}, IM_COL32(170, 176, 186, 255), "Premium");

        drawSeries(draw, calls, IM_COL32(72, 180, 255, 255), m_priceField, first, last,
                   left, top, width, height, minY, maxY);
        drawSeries(draw, puts, IM_COL32(255, 169, 74, 255), m_priceField, first, last,
                   left, top, width, height, minY, maxY);
        if (m_showCombined)
            drawSeries(draw, combined, IM_COL32(122, 220, 140, 255), m_priceField, first, last,
                       left, top, width, height, minY, maxY);

        float legendX = left + 8.0f;
        draw->AddText({legendX, top + 7.0f}, IM_COL32(72, 180, 255, 255), "CALL"); legendX += 52.0f;
        draw->AddText({legendX, top + 7.0f}, IM_COL32(255, 169, 74, 255), "PUT"); legendX += 42.0f;
        if (m_showCombined) draw->AddText({legendX, top + 7.0f}, IM_COL32(122, 220, 140, 255), "CALL + PUT");
        ImGui::Dummy(avail);
    } else {
        ImGui::TextDisabled("Waiting for broker premium updates for the selected call and put contracts.");
    }
    ImGui::End();
}
}
