#include "ui/tools/VannaCharmExposureWindow.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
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
constexpr double kNsPerSecond = 1'000'000'000.0;
constexpr double kNsPerDay = 86'400.0 * kNsPerSecond;
constexpr double kNsPerYear = 365.0 * kNsPerDay;
constexpr int kIndiaOffsetMinutes = 330;

std::string expiryText(TimestampNs value) {
    using namespace std::chrono;
    const year_month_day date{floor<days>(sys_time<nanoseconds>{nanoseconds{value}})};
    char out[32];
    std::snprintf(out, sizeof(out), "%02u %02u %04d", unsigned(date.day()), unsigned(date.month()), int(date.year()));
    return out;
}

struct RawExposure { double vanna = 0.0, charm = 0.0; std::size_t contracts = 0; };

RawExposure calculate(const std::vector<OptionContractQuote>& quotes, double spot,
                      TimestampNs now, bool callPositive, bool timeWeight) {
    RawExposure total;
    if (!(spot > 0.0)) return total;
    constexpr double sqrtTwoPi = 2.5066282746310002;
    for (const auto& quote : quotes) {
        if (!quote.openInterest || !quote.impliedVolatility || *quote.openInterest <= 0.0 ||
            quote.contract.strikePrice <= 0.0 || *quote.impliedVolatility <= 0.0 || quote.contract.expiry <= 0) continue;
        const double sigma = *quote.impliedVolatility / 100.0;
        const double remainingNs = std::max<double>(double(quote.contract.expiry - now), 60.0 * kNsPerSecond);
        const double years = remainingNs / kNsPerYear;
        const double rootT = std::sqrt(years);
        const double logMoneyness = std::log(spot / quote.contract.strikePrice);
        const double d1 = (logMoneyness + 0.5 * sigma * sigma * years) / (sigma * rootT);
        const double d2 = d1 - sigma * rootT;
        const double density = std::exp(-0.5 * d1 * d1) / sqrtTwoPi;
        // Black-Scholes with zero rates/dividend yield: vanna per 1 vol point,
        // charm as calendar-time delta decay per day.
        const double vanna = -density * d2 / sigma * 0.01;
        const double charm = density * (logMoneyness - 0.5 * sigma * sigma * years) /
            (2.0 * sigma * years * rootT * 365.0);
        const double sign = (quote.contract.right == OptionRight::Call) == callPositive ? 1.0 : -1.0;
        const double weight = timeWeight ? std::sqrt(1.0 / std::max(remainingNs / kNsPerDay, 1.0 / 390.0)) : 1.0;
        const double contractScale = *quote.openInterest * 100.0 * spot * sign * weight;
        total.vanna += vanna * contractScale;
        total.charm += charm * contractScale;
        ++total.contracts;
    }
    return total;
}

void labelCombo(const char* label, const char* id, const char* preview, float width,
                const std::function<void()>& drawItems) {
    ImGui::TextUnformatted(label);
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, preview)) { drawItems(); ImGui::EndCombo(); }
}

std::vector<double> zScores(const std::vector<double>& values) {
    std::vector<double> result(values.size(), 0.0);
    if (values.size() < 2) return result;
    double mean = 0.0;
    for (double value : values) mean += value;
    mean /= static_cast<double>(values.size());
    double variance = 0.0;
    for (double value : values) variance += (value - mean) * (value - mean);
    const double deviation = std::sqrt(variance / static_cast<double>(values.size()));
    if (deviation > 1e-12) for (std::size_t i=0;i<values.size();++i) result[i] = (values[i] - mean) / deviation;
    return result;
}

std::pair<double,double> rangeOf(const std::vector<double>& values, bool independent,
                                double commonMin, double commonMax) {
    if (!independent) return {commonMin, commonMax};
    if (values.empty()) return {-1.0, 1.0};
    auto [lo, hi] = std::minmax_element(values.begin(), values.end());
    double minimum = std::min(0.0, *lo), maximum = std::max(0.0, *hi);
    if (maximum - minimum < 1e-12) { minimum -= 1.0; maximum += 1.0; }
    const double pad = (maximum - minimum) * 0.08;
    return {minimum - pad, maximum + pad};
}
}

void VannaCharmExposureWindow::draw(Chart& chart, const InstrumentCatalog& instruments, bool& open,
                                    const Rect* embeddedBounds, std::string_view embeddedId) {
    constexpr std::uint64_t demandId = (std::uint64_t{2} << 60);
    if (!open) { chart.setOptionChainToolDemand(demandId | m_instanceId, false, chart.activeInstrument()); return; }
    const bool embedded = embeddedBounds != nullptr;
    if (embedded) {
        ImGui::SetNextWindowPos({float(embeddedBounds->x), float(embeddedBounds->y)}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({float(embeddedBounds->w), float(embeddedBounds->h)}, ImGuiCond_Always);
    } else ImGui::SetNextWindowSize({1060, 640}, ImGuiCond_FirstUseEver);
    std::string windowId = "Vanna / Charm Exposure###vanna_charm_" + std::to_string(m_instanceId);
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
    const char* selectedSymbol = m_symbol.empty() ? "Index" : m_symbol.c_str();
    labelCombo("Underlying", "##exposure_underlying", selectedSymbol, 112.0f, [&] {
        for (const auto& choice : indexChoices) {
            const auto& item = *choice.instrument;
            const std::string text = choice.label;
            if (ImGui::Selectable(text.c_str(), item.cacheKey() == m_underlyingKey)) {
                m_underlyingKey = item.cacheKey(); m_symbol = item.symbol; m_expiry = 0; m_samples.clear();
            }
        }
    });
    ImGui::SameLine(0.0f, 10.0f);

    const auto expiries = chart.optionExpiries(m_underlyingKey);
    if (m_expiry && !std::binary_search(expiries.begin(), expiries.end(), m_expiry)) m_expiry = 0;
    const std::string expiryPreview = m_expiry ? expiryText(m_expiry) : "All";
    labelCombo("Expiry", "##exposure_expiry", expiryPreview.c_str(), 92.0f, [&] {
        if (ImGui::Selectable("All", m_expiry == 0)) m_expiry = 0;
        for (const auto expiry : expiries) {
            const std::string text = expiryText(expiry);
            if (ImGui::Selectable(text.c_str(), m_expiry == expiry)) m_expiry = expiry;
        }
    });
    ImGui::SameLine(0.0f, 10.0f);

    static constexpr const char* signOptions[] = {"Call + / Put -", "Call - / Put +"};
    ImGui::TextUnformatted("Dealer sign"); ImGui::SameLine(0.0f, 4.0f); ImGui::SetNextItemWidth(130.0f);
    if (ImGui::BeginCombo("##exposure_sign", signOptions[m_signConvention])) {
        for (int i=0;i<2;++i) if (ImGui::Selectable(signOptions[i], m_signConvention == i)) {
            m_signConvention = i; m_samples.clear();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0.0f, 10.0f);
    static constexpr const char* normalizeOptions[] = {"Raw", "Z-score"};
    ImGui::TextUnformatted("Normalize"); ImGui::SameLine(0.0f, 4.0f); ImGui::SetNextItemWidth(82.0f);
    ImGui::Combo("##exposure_normalize", &m_normalization, normalizeOptions, 2);
    ImGui::NewLine();
    if (m_normalization == 1) {
        ImGui::SameLine(0.0f, 8.0f); ImGui::TextUnformatted("N days"); ImGui::SameLine(0.0f, 4.0f);
        ImGui::SetNextItemWidth(62.0f); ImGui::SliderInt("##exposure_days", &m_days, 1, 30, "%d");
    }
    ImGui::SameLine(0.0f, 8.0f); ImGui::TextUnformatted("TTE weight"); ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::Checkbox("##exposure_tte", &m_timeWeight)) m_samples.clear();
    ImGui::SameLine(0.0f, 8.0f); ImGui::TextUnformatted("Vanna scale"); ImGui::SameLine(0.0f, 4.0f);
    ImGui::Checkbox("##exposure_vanna_scale", &m_independentVannaScale);
    ImGui::SameLine(0.0f, 8.0f); ImGui::TextUnformatted("Charm scale"); ImGui::SameLine(0.0f, 4.0f);
    ImGui::Checkbox("##exposure_charm_scale", &m_independentCharmScale);
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::TextDisabled("Black-Scholes, zero rates; Vanna per IV point, Charm per day");

    if (m_previousExpiry != m_expiry || m_previousSign != m_signConvention) m_samples.clear();
    m_previousExpiry = m_expiry; m_previousSign = m_signConvention;
    const auto spot = chart.optionSpot(m_underlyingKey);
    const auto quotes = chart.optionChainSnapshot(m_underlyingKey, m_expiry);
    const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (spot && !quotes.empty() && (m_lastSampleTime == 0 || now - m_lastSampleTime >= 60LL * 1'000'000'000LL)) {
        const auto exposure = calculate(quotes, *spot, now, m_signConvention == 0, m_timeWeight);
        if (exposure.contracts > 0) {
            m_samples.push_back({now, exposure.vanna, exposure.charm});
            m_lastSampleTime = now;
            constexpr std::size_t maxSamples = 30 * 24 * 60;
            if (m_samples.size() > maxSamples) m_samples.erase(m_samples.begin(), m_samples.begin() + 60);
        }
    }
    if (m_normalization == 1 && !m_samples.empty()) {
        const TimestampNs cutoff = now - static_cast<TimestampNs>(m_days) * 24LL * 60LL * 60LL * 1'000'000'000LL;
        while (m_samples.size() > 1 && m_samples.front().timestamp < cutoff) m_samples.erase(m_samples.begin());
    }

    ImGui::Separator();
    if (m_normalization == 1 && m_samples.size() < 2)
        ImGui::TextDisabled("Collecting live one-minute samples for the %d-day z-score baseline.", m_days);
    if (!spot) {
        ImGui::TextDisabled("Waiting for the broker's underlying spot price.");
        ImGui::End(); return;
    }
    std::vector<double> rawVanna, rawCharm;
    rawVanna.reserve(m_samples.size()); rawCharm.reserve(m_samples.size());
    for (const auto& sample : m_samples) { rawVanna.push_back(sample.vanna); rawCharm.push_back(sample.charm); }
    const auto vannaValues = m_normalization == 1 ? zScores(rawVanna) : rawVanna;
    const auto charmValues = m_normalization == 1 ? zScores(rawCharm) : rawCharm;
    if (vannaValues.empty()) {
        ImGui::TextDisabled("Waiting for option-chain OI and IV updates. Vanna and Charm are derived from Black-Scholes using zero rates.");
        ImGui::End(); return;
    }

    const ImVec2 start = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float left = start.x + 76.0f, right = start.x + avail.x - 72.0f;
    const float top = start.y + 14.0f, bottom = start.y + avail.y - 58.0f;
    const float width = std::max(0.0f, right - left), height = std::max(0.0f, bottom - top);
    ImDrawList* draw = ImGui::GetWindowDrawList();

    double commonMin = 0.0, commonMax = 0.0;
    for (double value : vannaValues) { commonMin = std::min(commonMin, value); commonMax = std::max(commonMax, value); }
    for (double value : charmValues) { commonMin = std::min(commonMin, value); commonMax = std::max(commonMax, value); }
    if (commonMax - commonMin < 1e-12) { commonMin -= 1.0; commonMax += 1.0; }
    const auto [vannaMin, vannaMax] = rangeOf(vannaValues, m_independentVannaScale, commonMin, commonMax);
    const auto [charmMin, charmMax] = rangeOf(charmValues, m_independentCharmScale, commonMin, commonMax);
    if (width > 0 && height > 0) {
        draw->AddRectFilled({left, top}, {right, bottom}, IM_COL32(18, 20, 23, 255));
        draw->AddRect({left, top}, {right, bottom}, IM_COL32(60, 64, 72, 255));

        using namespace std::chrono;
        const auto civil = timeutil::toCivil(now, kIndiaOffsetMinutes);
        const bool afterOnePm = civil.hour >= 13;
        std::vector<double> recentAbs;
        const std::size_t recentStart = m_samples.size() > 20 ? m_samples.size() - 20 : 0;
        for (std::size_t i=recentStart;i<m_samples.size();++i) recentAbs.push_back(std::abs(charmValues[i]));
        double strongThreshold = 0.0;
        if (!recentAbs.empty()) {
            std::sort(recentAbs.begin(), recentAbs.end());
            strongThreshold = recentAbs[static_cast<std::size_t>(0.75 * double(recentAbs.size() - 1))];
        }
        const double latestCharm = charmValues.back();
        if (afterOnePm && m_samples.size() >= 4 && std::abs(latestCharm) >= strongThreshold && std::abs(latestCharm) > 1e-12) {
            const ImU32 tint = latestCharm > 0.0 ? IM_COL32(32, 145, 95, 42) : IM_COL32(190, 60, 65, 42);
            draw->AddRectFilled({left, top}, {right, bottom}, tint);
        }

        const double zeroRatio = std::clamp((0.0 - vannaMin) / std::max(1e-12, vannaMax - vannaMin), 0.0, 1.0);
        const float zeroY = bottom - static_cast<float>(zeroRatio) * height;
        draw->AddLine({left, zeroY}, {right, zeroY}, IM_COL32(100, 105, 115, 255), 1.0f);
        for (int i=0;i<=4;++i) {
            const float ratio = float(i) / 4.0f;
            const float y = top + ratio * height;
            draw->AddLine({left, y}, {right, y}, IM_COL32(44, 47, 53, 255));
            char text[40];
            const double vValue = vannaMax - ratio * (vannaMax - vannaMin);
            std::snprintf(text, sizeof(text), "%.3g", vValue);
            const ImVec2 labelSize = ImGui::CalcTextSize(text);
            draw->AddText({left - labelSize.x - 8.0f, y - labelSize.y * 0.5f}, IM_COL32(72, 180, 255, 255), text);
            if (m_independentCharmScale) {
                const double cValue = charmMax - ratio * (charmMax - charmMin);
                std::snprintf(text, sizeof(text), "%.3g", cValue);
                draw->AddText({right + 8.0f, y - labelSize.y * 0.5f}, IM_COL32(255, 169, 74, 255), text);
            }
        }

        const TimestampNs first = m_samples.front().timestamp, last = m_samples.back().timestamp;
        std::vector<ImVec2> charmPoints;
        charmPoints.reserve(m_samples.size());
        const double vannaSpan = std::max(1e-12, vannaMax - vannaMin);
        const double charmSpan = std::max(1e-12, charmMax - charmMin);
        for (std::size_t i=0;i<m_samples.size();++i) {
            const auto timestamp = m_samples[i].timestamp;
            const float x = left + float(double(timestamp - first) / double(std::max<TimestampNs>(1, last - first))) * width;
            const float vRatio = float((vannaValues[i] - vannaMin) / vannaSpan);
            const float vY = bottom - vRatio * height;
            const float cRatio = float((charmValues[i] - charmMin) / charmSpan);
            const float cY = bottom - cRatio * height;
            charmPoints.push_back({x, cY});
            const float barWidth = std::max(2.0f, std::min(10.0f, width / std::max<std::size_t>(m_samples.size(), 1) * 0.72f));
            const ImU32 barColor = vannaValues[i] >= 0.0 ? IM_COL32(72, 180, 255, 190) : IM_COL32(103, 125, 220, 190);
            draw->AddRectFilled({x - barWidth * 0.5f, std::min(vY, zeroY)},
                                {x + barWidth * 0.5f, std::max(vY, zeroY)}, barColor);
        }
        for (std::size_t i=1;i<charmPoints.size();++i)
            draw->AddLine(charmPoints[i-1], charmPoints[i], IM_COL32(255, 169, 74, 255), 2.0f);

        for (int i=0;i<=4;++i) {
            const float ratio = float(i)/4.0f;
            const float x = left + ratio * width;
            const TimestampNs timestamp = first + static_cast<TimestampNs>(double(last-first)*ratio);
            const auto text = timeutil::formatAxisLabel(timestamp, last-first, kIndiaOffsetMinutes);
            const ImVec2 size = ImGui::CalcTextSize(text.c_str());
            draw->AddText({x-size.x*0.5f,bottom+7.0f},IM_COL32(170,176,186,255),text.c_str());
        }
        draw->AddText({left+8.0f,top+7.0f},IM_COL32(72,180,255,255),"VANNA HISTOGRAM");
        draw->AddText({left+150.0f,top+7.0f},IM_COL32(255,169,74,255),"CHARM LINE");
        draw->AddText({start.x+2.0f,top+30.0f},IM_COL32(72,180,255,255),"Vanna");
        if (m_independentCharmScale) draw->AddText({right+8.0f,top+30.0f},IM_COL32(255,169,74,255),"Charm");
        ImGui::Dummy(avail);
    }
    ImGui::End();
}
}
