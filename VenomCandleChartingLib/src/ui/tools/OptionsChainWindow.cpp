#include "ui/tools/OptionsChainWindow.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <string>

#include <imgui.h>

#include "charts/Chart.h"
#include "data/Instrument.h"
#include "ui/tools/OptionIndexChoices.h"

namespace vc {
namespace {

struct StrikePair {
    const OptionContractQuote* call = nullptr;
    const OptionContractQuote* put = nullptr;
};

void cell(const std::optional<double>& value, const char* format = "%.2f")
{
    ImGui::TableNextColumn();
    if (value) ImGui::Text(format, *value);
    else ImGui::TextDisabled("—");
}

void oiChangeCell(const std::optional<double>& value)
{
    ImGui::TableNextColumn();
    if (!value) { ImGui::TextDisabled("—"); return; }
    const ImVec4 color = *value >= 0.0 ? ImVec4{0.18f, 0.88f, 0.72f, 1.0f}
                                         : ImVec4{0.96f, 0.34f, 0.25f, 1.0f};
    ImGui::TextColored(color, "%.0f", *value);
}

std::string expiryLabel(TimestampNs timestamp)
{
    using namespace std::chrono;
    const sys_time<nanoseconds> point{nanoseconds{timestamp}};
    const year_month_day date{floor<days>(point)};
    char text[24];
    std::snprintf(text, sizeof(text), "%02u %s %04d",
        static_cast<unsigned>(date.day()),
        ("Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec" +
         (static_cast<unsigned>(date.month()) - 1u) * 4u),
        static_cast<int>(date.year()));
    return text;
}

} // namespace

void OptionsChainWindow::draw(Chart& chart, const InstrumentCatalog& instruments, bool& open,
                              const Rect* embeddedBounds, std::string_view embeddedId)
{
    if (!open) {
        chart.setOptionChainToolDemand(m_instanceId, false, chart.activeInstrument());
        m_centerAtmOnNextDraw = true;
        return;
    }
    const bool embedded = embeddedBounds != nullptr;
    if (embedded) {
        ImGui::SetNextWindowPos({static_cast<float>(embeddedBounds->x),
                                 static_cast<float>(embeddedBounds->y)}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({static_cast<float>(embeddedBounds->w),
                                  static_cast<float>(embeddedBounds->h)}, ImGuiCond_Always);
    } else {
        ImGui::SetNextWindowSize({1180.0f, 650.0f}, ImGuiCond_FirstUseEver);
    }
    std::string windowId = "Options Chain###options_chain_" + std::to_string(m_instanceId);
    if (embedded && !embeddedId.empty()) windowId += "_" + std::string(embeddedId);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_HorizontalScrollbar;
    if (embedded) {
        flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoBringToFrontOnFocus;
    }
    if (!ImGui::Begin(windowId.c_str(), embedded ? nullptr : &open, flags)) {
        ImGui::End();
        return;
    }

    const Instrument& active = chart.activeInstrument();
    const auto choices = optionIndexChoices(instruments);
    auto choiceForKey = [&](std::string_view key) -> const OptionIndexChoice* {
        for (const auto& choice : choices)
            if (choice.instrument->cacheKey() == key) return &choice;
        return nullptr;
    };
    if (m_underlyingKey.empty()) {
        const Instrument* initial = active.isIndex && choiceForKey(active.cacheKey())
            ? &active : choices.front().instrument;
        if (!initial) for (const auto& choice : choices) if (choice.instrument) { initial = choice.instrument; break; }
        if (initial) {
            m_underlyingKey = initial->cacheKey();
            const auto* choice = choiceForKey(m_underlyingKey);
            m_symbol = choice ? choice->label : initial->symbol;
        }
    }

    const float titleWidth = 265.0f;
    ImGui::SetCursorPosX(std::max(8.0f, (ImGui::GetWindowWidth() - titleWidth) * 0.5f));
    const auto* activeChoice = choiceForKey(m_underlyingKey);
    const char* selectedSymbol = activeChoice ? activeChoice->label : (m_symbol.empty() ? "Select index" : m_symbol.c_str());
    if (activeChoice) chart.setOptionChainToolDemand(m_instanceId, true, *activeChoice->instrument);
    ImGui::SetNextItemWidth(145.0f);
    if (ImGui::BeginCombo("##option_chain_index", selectedSymbol, ImGuiComboFlags_HeightLargest)) {
        for (const auto& choice : choices) {
            if (!choice.instrument) continue;
            const bool selected = choice.instrument->cacheKey() == m_underlyingKey;
            if (ImGui::Selectable(choice.label, selected)) {
                m_underlyingKey = choice.instrument->cacheKey();
                m_symbol = choice.label;
                m_expiry = 0;
                m_centerAtmOnNextDraw = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine();
    const auto availableExpiries = chart.optionExpiries(m_underlyingKey);
    const TimestampNs oldExpiry = m_expiry;
    if (m_expiry == 0 && !availableExpiries.empty()) m_expiry = availableExpiries.front();
    if (m_expiry != 0 && !std::binary_search(availableExpiries.begin(), availableExpiries.end(), m_expiry))
        m_expiry = availableExpiries.empty() ? 0 : availableExpiries.front();
    if (m_expiry != oldExpiry) m_centerAtmOnNextDraw = true;
    const char* expiryText = m_expiry == 0 ? "Expiry" : nullptr;
    std::string currentExpiry;
    if (m_expiry != 0) { currentExpiry = expiryLabel(m_expiry); expiryText = currentExpiry.c_str(); }
    ImGui::SetNextItemWidth(112.0f);
    if (ImGui::BeginCombo("##option_chain_expiry", expiryText)) {
        for (const auto expiry : availableExpiries) {
            const std::string label = expiryLabel(expiry);
            if (ImGui::Selectable(label.c_str(), m_expiry == expiry)) {
                m_expiry = expiry;
                m_centerAtmOnNextDraw = true;
            }
        }
        ImGui::EndCombo();
    }

    ImGui::Separator();
    m_rows = chart.optionChainSnapshot(m_underlyingKey, m_expiry);
    std::map<double, StrikePair> byStrike;
    for (const auto& quote : m_rows) {
        auto& pair = byStrike[quote.contract.strikePrice];
        (quote.contract.right == OptionRight::Call ? pair.call : pair.put) = &quote;
    }
    const auto spot = chart.optionSpot(m_underlyingKey);
    std::optional<double> atmStrike;
    if (spot && !byStrike.empty()) {
        auto upper = byStrike.lower_bound(*spot);
        if (upper == byStrike.begin()) atmStrike = upper->first;
        else if (upper == byStrike.end()) atmStrike = std::prev(upper)->first;
        else {
            const auto lower = std::prev(upper);
            atmStrike = (*spot - lower->first <= upper->first - *spot) ? lower->first : upper->first;
        }
    }

    constexpr ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuterH |
        ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable | ImGuiTableFlags_ScrollX;
    if (ImGui::BeginTable("##option_chain", 19, tableFlags, {0.0f, 0.0f})) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Rho", ImGuiTableColumnFlags_WidthFixed, 52);
        ImGui::TableSetupColumn("Vega", ImGuiTableColumnFlags_WidthFixed, 52);
        ImGui::TableSetupColumn("Gamma", ImGuiTableColumnFlags_WidthFixed, 58);
        ImGui::TableSetupColumn("Theta", ImGuiTableColumnFlags_WidthFixed, 58);
        ImGui::TableSetupColumn("Delta", ImGuiTableColumnFlags_WidthFixed, 58);
        ImGui::TableSetupColumn("IV", ImGuiTableColumnFlags_WidthFixed, 48);
        ImGui::TableSetupColumn("Call OI", ImGuiTableColumnFlags_WidthFixed, 72);
        ImGui::TableSetupColumn("OI Chg", ImGuiTableColumnFlags_WidthFixed, 68);
        ImGui::TableSetupColumn("Call LTP", ImGuiTableColumnFlags_WidthFixed, 74);
        ImGui::TableSetupColumn("Strike", ImGuiTableColumnFlags_WidthFixed, 112);
        ImGui::TableSetupColumn("Put LTP", ImGuiTableColumnFlags_WidthFixed, 74);
        ImGui::TableSetupColumn("Put OI", ImGuiTableColumnFlags_WidthFixed, 72);
        ImGui::TableSetupColumn("OI Chg", ImGuiTableColumnFlags_WidthFixed, 68);
        ImGui::TableSetupColumn("IV", ImGuiTableColumnFlags_WidthFixed, 48);
        ImGui::TableSetupColumn("Delta", ImGuiTableColumnFlags_WidthFixed, 58);
        ImGui::TableSetupColumn("Theta", ImGuiTableColumnFlags_WidthFixed, 58);
        ImGui::TableSetupColumn("Gamma", ImGuiTableColumnFlags_WidthFixed, 58);
        ImGui::TableSetupColumn("Vega", ImGuiTableColumnFlags_WidthFixed, 52);
        ImGui::TableSetupColumn("Rho", ImGuiTableColumnFlags_WidthFixed, 52);
        ImGui::TableHeadersRow();

        for (auto it = byStrike.begin(); it != byStrike.end(); ++it) {
            const auto& pair = it->second;
            const auto* call = pair.call;
            const auto* put = pair.put;
            const double strike = it->first;
            const bool isAtm = atmStrike && strike == *atmStrike;
            const bool callItm = spot && strike < *spot;
            const bool putItm = spot && strike > *spot;
            constexpr ImU32 otmBackground = IM_COL32(42, 44, 49, 255);
            constexpr ImU32 itmBackground = IM_COL32(27, 29, 33, 255);
            constexpr ImU32 atmBackground = IM_COL32(47, 43, 44, 255);
            ImGui::TableNextRow(ImGuiTableRowFlags_None, isAtm ? 40.0f : 26.0f);
            if (spot) {
                for (int column = 0; column <= 8; ++column)
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, isAtm ? atmBackground : (callItm ? itmBackground : otmBackground), column);
                for (int column = 10; column < 19; ++column)
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, isAtm ? atmBackground : (putItm ? itmBackground : otmBackground), column);
            }
            if (isAtm && m_centerAtmOnNextDraw) ImGui::SetScrollHereY(0.5f);
            cell(call ? call->rho : std::optional<double>{});
            cell(call ? call->vega : std::optional<double>{});
            cell(call ? call->gamma : std::optional<double>{}, "%.4f");
            cell(call ? call->theta : std::optional<double>{});
            cell(call ? call->delta : std::optional<double>{});
            cell(call ? call->impliedVolatility : std::optional<double>{});
            cell(call ? call->openInterest : std::optional<double>{}, "%.0f");
            oiChangeCell(call ? call->oiChange : std::optional<double>{});
            cell(call ? call->ltp : std::optional<double>{});
            ImGui::TableNextColumn();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 10.0f);
            if (isAtm && spot) {
                ImGui::TextColored(ImVec4{0.96f, 0.74f, 0.35f, 1.0f}, "ATM  %.2f", strike);
                ImGui::TextColored(ImVec4{0.90f, 0.91f, 0.93f, 1.0f}, "₹ %.2f", *spot);
            } else ImGui::Text("%.2f", strike);
            cell(put ? put->ltp : std::optional<double>{});
            cell(put ? put->openInterest : std::optional<double>{}, "%.0f");
            oiChangeCell(put ? put->oiChange : std::optional<double>{});
            cell(put ? put->impliedVolatility : std::optional<double>{});
            cell(put ? put->delta : std::optional<double>{});
            cell(put ? put->theta : std::optional<double>{});
            cell(put ? put->gamma : std::optional<double>{}, "%.4f");
            cell(put ? put->vega : std::optional<double>{});
            cell(put ? put->rho : std::optional<double>{});
            if (isAtm && m_centerAtmOnNextDraw) m_centerAtmOnNextDraw = false;
        }
        ImGui::EndTable();
    }
    if (m_rows.empty()) ImGui::TextDisabled("Waiting for option-chain data for %s", selectedSymbol);
    ImGui::End();
}

} // namespace vc
