#include "indicators/builtin/overlay/MarketProfile.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <numeric>
#include <set>

#include <imgui.h>

#include "data/CandleSeries.h"

namespace vc {
namespace {

std::int64_t floorDiv(std::int64_t value, std::int64_t divisor)
{
    const auto quotient = value / divisor;
    const auto remainder = value % divisor;
    return remainder < 0 ? quotient - 1 : quotient;
}

void readColor(std::istream& in, Color& color)
{
    in >> color.r >> color.g >> color.b >> color.a;
    color.r = std::clamp(color.r, 0.0f, 1.0f);
    color.g = std::clamp(color.g, 0.0f, 1.0f);
    color.b = std::clamp(color.b, 0.0f, 1.0f);
    color.a = std::clamp(color.a, 0.0f, 1.0f);
}

bool colorEditor(const char* label, Color& color)
{
    float rgba[] = {color.r, color.g, color.b, color.a};
    if (!ImGui::ColorEdit4(label, rgba, ImGuiColorEditFlags_NoInputs |
                          ImGuiColorEditFlags_AlphaPreview | ImGuiColorEditFlags_PickerHueWheel))
        return false;
    color = {rgba[0], rgba[1], rgba[2], rgba[3]};
    return true;
}

} // namespace

MarketProfile::MarketProfile(std::filesystem::path stateDirectory, bool persistState)
    : m_stateDirectory(std::move(stateDirectory)), m_persistState(persistState)
{
    if (m_stateDirectory.empty())
        m_stateDirectory = std::filesystem::path("config") / "indicators" / "TimeProfile";

    addBoolParam("Visible", &visible);
    addIntParam("TPO bracket minutes", &m_bracketMinutes, 5, 120);
    addIntParam("Profile period (0 daily, 1 weekly, 2 composite)", &m_profilePeriod, 0, 2);
    addIntParam("Composite sessions", &m_compositeSessions, 1, 60);
    addIntParam("Initial balance brackets", &m_initialBalancePeriods, 1, 8);
    addDoubleParam("Minimum tick size", &m_tickSize, 0.000001, 100000.0, "%.6f");
    addIntParam("Ticks grouped per row", &m_ticksPerRow, 1, 1000);
    addIntParam("Session timezone offset (minutes from UTC)", &m_timezoneOffsetMinutes, -720, 840);
    addIntParam("Session open minute (local day)", &m_sessionOpenMinute, 0, 1439);
    addIntParam("Session close minute (local day)", &m_sessionCloseMinute, 0, 1439);
    addFloatParam("Value area percent", &m_valueAreaPercent, 50.0f, 99.0f, "%.1f%%");
    addIntParam("Profile width (px)", &m_widthPixels, 80, 600);
    addBoolParam("Include extended hours", &m_extendedHours);
    addBoolParam("Show TPO letters", &m_showLetters);
    addBoolParam("Highlight single prints", &m_showSinglePrints);
    addBoolParam("Show POC", &m_showPoc);
    addBoolParam("Show value area", &m_showValueArea);
    addBoolParam("Show initial balance", &m_showInitialBalance);
    addBoolParam("Show open / midpoint / last", &m_showOpenMidCurrent);
    addBoolParam("Overlay volume profile", &m_showVolumeProfile);
    addColorParam("POC color", &m_pocColor);
    addColorParam("Value area color", &m_valueAreaColor);
    addColorParam("Session marker color", &m_markerColor);
    loadColors();
}

MarketProfile::~MarketProfile()
{
    if (m_persistState) {
        saveSymbolSettings();
        saveColors();
    }
}

std::string MarketProfile::safeName(std::string_view name)
{
    std::string result;
    result.reserve(name.size() + 16);
    std::uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char ch : name) {
        hash ^= ch;
        hash *= 1099511628211ULL;
        result.push_back((std::isalnum(ch) || ch == '-' || ch == '_') ? static_cast<char>(ch) : '_');
    }
    result += "_" + std::to_string(hash);
    return result.empty() ? "default" : result;
}

std::filesystem::path MarketProfile::symbolSettingsPath() const
{
    return m_stateDirectory / (safeName(m_activeSymbol) + ".ini");
}

void MarketProfile::setActiveSymbol(std::string_view symbol)
{
    if (symbol == m_activeSymbol) return;
    saveSymbolSettings();
    m_activeSymbol.assign(symbol);
    m_bracketMinutes = 30;
    m_profilePeriod = 0;
    m_compositeSessions = 5;
    m_initialBalancePeriods = 2;
    m_tickSize = 0.05;
    m_ticksPerRow = 1;
    m_timezoneOffsetMinutes = 330;
    m_sessionOpenMinute = 555;
    m_sessionCloseMinute = 930;
    m_valueAreaPercent = 70.0f;
    m_widthPixels = 240;
    m_extendedHours = false;
    m_snapLeft = true;
    m_showLetters = true;
    m_showSinglePrints = true;
    m_showPoc = true;
    m_showValueArea = true;
    m_showInitialBalance = true;
    m_showOpenMidCurrent = false;
    m_showVolumeProfile = false;
    loadSymbolSettings();
    if (const auto found = m_symbolColors.find(m_activeSymbol); found != m_symbolColors.end()) {
        m_lowColor = found->second.first;
        m_highColor = found->second.second;
    } else {
        m_lowColor = m_defaultLowColor;
        m_highColor = m_defaultHighColor;
    }
    m_editLowColor = m_lowColor;
    m_editHighColor = m_highColor;
    resetSettingsDraft();
    invalidate();
}

void MarketProfile::loadSymbolSettings()
{
    std::ifstream in(symbolSettingsPath());
    std::string key;
    while (in >> key) {
        if (key == "bracket") in >> m_bracketMinutes;
        else if (key == "period") in >> m_profilePeriod;
        else if (key == "composite") in >> m_compositeSessions;
        else if (key == "ibPeriods") in >> m_initialBalancePeriods;
        else if (key == "tickSize") in >> m_tickSize;
        else if (key == "ticksPerRow") in >> m_ticksPerRow;
        else if (key == "timezone") in >> m_timezoneOffsetMinutes;
        else if (key == "openMinute") in >> m_sessionOpenMinute;
        else if (key == "closeMinute") in >> m_sessionCloseMinute;
        else if (key == "valueArea") in >> m_valueAreaPercent;
        else if (key == "width") in >> m_widthPixels;
        else if (key == "extended") in >> m_extendedHours;
        else if (key == "letters") in >> m_showLetters;
        else if (key == "singlePrints") in >> m_showSinglePrints;
        else if (key == "poc") in >> m_showPoc;
        else if (key == "showValueArea") in >> m_showValueArea;
        else if (key == "ib") in >> m_showInitialBalance;
        else if (key == "markers") in >> m_showOpenMidCurrent;
        else if (key == "volumeProfile") in >> m_showVolumeProfile;
        else if (key == "pocColor") readColor(in, m_pocColor);
        else if (key == "valueAreaColor") readColor(in, m_valueAreaColor);
        else if (key == "markerColor") readColor(in, m_markerColor);
        else { std::string ignored; std::getline(in, ignored); }
    }
    m_bracketMinutes = std::clamp(m_bracketMinutes, 5, 120);
    m_profilePeriod = std::clamp(m_profilePeriod, 0, 2);
    m_compositeSessions = std::clamp(m_compositeSessions, 1, 60);
    m_initialBalancePeriods = std::clamp(m_initialBalancePeriods, 1, 8);
    m_ticksPerRow = std::clamp(m_ticksPerRow, 1, 1000);
    m_timezoneOffsetMinutes = std::clamp(m_timezoneOffsetMinutes, -720, 840);
    m_sessionOpenMinute = std::clamp(m_sessionOpenMinute, 0, 1439);
    m_sessionCloseMinute = std::clamp(m_sessionCloseMinute, 0, 1439);
    m_valueAreaPercent = std::clamp(m_valueAreaPercent, 50.0f, 99.0f);
    m_widthPixels = std::clamp(m_widthPixels, 80, 600);
    if (!std::isfinite(m_tickSize) || m_tickSize <= 0.0) m_tickSize = 0.05;
}

void MarketProfile::saveSymbolSettings() const
{
    if (m_activeSymbol.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(m_stateDirectory, ec);
    std::ofstream out(symbolSettingsPath(), std::ios::trunc);
    if (!out) return;
    out << std::setprecision(9)
        << "bracket " << m_bracketMinutes << '\n'
        << "period " << m_profilePeriod << '\n'
        << "composite " << m_compositeSessions << '\n'
        << "ibPeriods " << m_initialBalancePeriods << '\n'
        << "tickSize " << m_tickSize << '\n'
        << "ticksPerRow " << m_ticksPerRow << '\n'
        << "timezone " << m_timezoneOffsetMinutes << '\n'
        << "openMinute " << m_sessionOpenMinute << '\n'
        << "closeMinute " << m_sessionCloseMinute << '\n'
        << "valueArea " << m_valueAreaPercent << '\n'
        << "width " << m_widthPixels << '\n'
        << "extended " << m_extendedHours << '\n'
        << "snapLeft " << m_snapLeft << '\n'
        << "letters " << m_showLetters << '\n'
        << "singlePrints " << m_showSinglePrints << '\n'
        << "poc " << m_showPoc << '\n'
        << "showValueArea " << m_showValueArea << '\n'
        << "ib " << m_showInitialBalance << '\n'
        << "markers " << m_showOpenMidCurrent << '\n'
        << "volumeProfile " << m_showVolumeProfile << '\n'
        << "pocColor " << m_pocColor.r << ' ' << m_pocColor.g << ' ' << m_pocColor.b << ' ' << m_pocColor.a << '\n'
        << "valueAreaColor " << m_valueAreaColor.r << ' ' << m_valueAreaColor.g << ' ' << m_valueAreaColor.b << ' ' << m_valueAreaColor.a << '\n'
        << "markerColor " << m_markerColor.r << ' ' << m_markerColor.g << ' ' << m_markerColor.b << ' ' << m_markerColor.a << '\n';
}

void MarketProfile::loadColors()
{
    std::ifstream in(m_stateDirectory / "colors.ini");
    std::string key;
    while (in >> key) {
        if (key == "default") {
            readColor(in, m_defaultLowColor);
            readColor(in, m_defaultHighColor);
        } else if (key == "symbol") {
            std::string symbol;
            Color low, high;
            if (in >> std::quoted(symbol)) {
                readColor(in, low);
                readColor(in, high);
                m_symbolColors[symbol] = {low, high};
            }
        } else { std::string ignored; std::getline(in, ignored); }
    }
}

void MarketProfile::saveColors() const
{
    std::error_code ec;
    std::filesystem::create_directories(m_stateDirectory, ec);
    std::ofstream out(m_stateDirectory / "colors.ini", std::ios::trunc);
    if (!out) return;
    out << std::setprecision(9)
        << "default " << m_defaultLowColor.r << ' ' << m_defaultLowColor.g << ' ' << m_defaultLowColor.b << ' ' << m_defaultLowColor.a << ' '
        << m_defaultHighColor.r << ' ' << m_defaultHighColor.g << ' ' << m_defaultHighColor.b << ' ' << m_defaultHighColor.a << '\n';
    for (const auto& [symbol, colors] : m_symbolColors)
        out << "symbol " << std::quoted(symbol) << ' '
            << colors.first.r << ' ' << colors.first.g << ' ' << colors.first.b << ' ' << colors.first.a << ' '
            << colors.second.r << ' ' << colors.second.g << ' ' << colors.second.b << ' ' << colors.second.a << '\n';
}

bool MarketProfile::drawSettingsUi()
{
    bool changed = OverlayIndicator::drawSettingsUi();
    ImGui::PushID(this);
    ImGui::Separator();
    ImGui::TextDisabled("TPO gradient colors");
    if (m_activeSymbol.empty()) ImGui::TextDisabled("No active symbol");
    else ImGui::Text("Symbol: %s", m_activeSymbol.c_str());

    bool colorChanged = false;
    colorChanged |= colorEditor("Low activity", m_editLowColor);
    colorChanged |= colorEditor("High activity", m_editHighColor);
    if (colorChanged && !m_activeSymbol.empty()) {
        m_symbolColors[m_activeSymbol] = {m_editLowColor, m_editHighColor};
        m_lowColor = m_editLowColor;
        m_highColor = m_editHighColor;
        saveColors();
        invalidate();
        changed = true;
    }
    ImGui::TextDisabled("Colors are saved for this symbol.");
    if (!m_activeSymbol.empty() && ImGui::Button("Remove symbol, keep color")) {
        m_defaultLowColor = m_editLowColor;
        m_defaultHighColor = m_editHighColor;
        m_symbolColors.erase(m_activeSymbol);
        m_lowColor = m_defaultLowColor;
        m_highColor = m_defaultHighColor;
        saveColors();
        invalidate();
        changed = true;
    }
    ImGui::PopID();
    return changed;
}

void MarketProfile::onSettingsChanged()
{
    m_bracketMinutes = std::clamp(m_bracketMinutes, 5, 120);
    m_profilePeriod = std::clamp(m_profilePeriod, 0, 2);
    m_compositeSessions = std::clamp(m_compositeSessions, 1, 60);
    m_initialBalancePeriods = std::clamp(m_initialBalancePeriods, 1, 8);
    m_ticksPerRow = std::clamp(m_ticksPerRow, 1, 1000);
    m_timezoneOffsetMinutes = std::clamp(m_timezoneOffsetMinutes, -720, 840);
    m_sessionOpenMinute = std::clamp(m_sessionOpenMinute, 0, 1439);
    m_sessionCloseMinute = std::clamp(m_sessionCloseMinute, 0, 1439);
    m_valueAreaPercent = std::clamp(m_valueAreaPercent, 50.0f, 99.0f);
    m_widthPixels = std::clamp(m_widthPixels, 80, 600);
    if (!std::isfinite(m_tickSize) || m_tickSize <= 0.0) m_tickSize = 0.05;
    saveSymbolSettings();
    saveColors();
    invalidate();
}

MarketProfile::BuildResult MarketProfile::build(const CandleSeries& series,
                                                const FootprintView& footprints,
                                                std::size_t first,
                                                std::size_t last,
                                                bool fixedRange) const
{
    struct BarInfo {
        std::size_t index;
        std::int64_t sessionDay;
        int minute;
        double low;
        double high;
    };
    BuildResult result;
    if (series.empty() || first >= series.size()) return result;
    last = std::min(last, series.size() - 1);
    if (last < first) return result;

    const int sessionOpen = m_extendedHours ? 0 : m_sessionOpenMinute;
    const int sessionClose = m_extendedHours ? 1440 : m_sessionCloseMinute;
    const bool overnight = sessionClose <= sessionOpen;
    const auto sessionFor = [&](TimestampNs timestamp, std::int64_t& day, int& minute) {
        const auto localSeconds = timestamp / 1'000'000'000LL +
            static_cast<std::int64_t>(m_timezoneOffsetMinutes) * 60;
        day = floorDiv(localSeconds, 86400);
        minute = static_cast<int>((localSeconds - day * 86400) / 60);
        if (!m_extendedHours) {
            const bool inside = overnight ? (minute >= sessionOpen || minute < sessionClose)
                                          : (minute >= sessionOpen && minute < sessionClose);
            if (!inside) return false;
            if (overnight && minute < sessionClose) --day;
        }
        return true;
    };

    std::vector<BarInfo> bars;
    bars.reserve(last - first + 1);
    std::int64_t latestSession = std::numeric_limits<std::int64_t>::lowest();
    for (std::size_t i = first; i <= last; ++i) {
        const Candle& candle = series[i];
        if (!std::isfinite(candle.low) || !std::isfinite(candle.high) || candle.high < candle.low) continue;
        std::int64_t day = 0;
        int minute = 0;
        if (!sessionFor(candle.openTime, day, minute)) continue;
        latestSession = std::max(latestSession, day);
        bars.push_back({i, day, minute, candle.low, candle.high});
    }
    if (bars.empty()) return result;

    const auto weekKey = [](std::int64_t day) { return floorDiv(day + 3, 7); };
    const auto latestWeek = weekKey(latestSession);
    std::set<std::int64_t> sessionDays;
    for (const auto& bar : bars) sessionDays.insert(bar.sessionDay);
    std::vector<std::int64_t> sortedSessionDays(sessionDays.begin(), sessionDays.end());
    const std::size_t firstCompositeIndex = sortedSessionDays.size() > static_cast<std::size_t>(m_compositeSessions)
        ? sortedSessionDays.size() - static_cast<std::size_t>(m_compositeSessions) : 0;
    const std::int64_t compositeStart = sortedSessionDays[firstCompositeIndex];
    const auto include = [&](std::int64_t day) {
        if (fixedRange) return true;
        if (m_profilePeriod == 0) return day == latestSession;
        if (m_profilePeriod == 1) return weekKey(day) == latestWeek;
        return day >= compositeStart && day <= latestSession;
    };
    std::int64_t profileStartDay = fixedRange ? sortedSessionDays.front() : m_profilePeriod == 0 ? latestSession
        : (m_profilePeriod == 1 ? latestSession - ((latestSession + 3) % 7 + 7) % 7 : compositeStart);
    const int sessionMinutes = overnight
        ? (1440 - sessionOpen + sessionClose) : (sessionClose - sessionOpen);
    const int bracketCount = std::max(1, (sessionMinutes + m_bracketMinutes - 1) / m_bracketMinutes);
    const double configuredRowSize = std::max(1e-9, m_tickSize * m_ticksPerRow);

    double minPrice = std::numeric_limits<double>::max();
    double maxPrice = std::numeric_limits<double>::lowest();
    std::map<unsigned, std::pair<double, double>> bracketRanges;
    bool haveInitialBalance = false;
    bool haveOpen = false;
    for (const BarInfo& bar : bars) {
        if (!include(bar.sessionDay)) continue;
        minPrice = std::min(minPrice, bar.low);
        maxPrice = std::max(maxPrice, bar.high);
        int minutesFromOpen = bar.minute - sessionOpen;
        if (minutesFromOpen < 0) minutesFromOpen += 1440;
        const int bracket = std::clamp(minutesFromOpen / m_bracketMinutes, 0, bracketCount - 1);
        const auto sessionOffset = static_cast<unsigned>(bar.sessionDay - profileStartDay);
        const unsigned period = sessionOffset * static_cast<unsigned>(bracketCount) + static_cast<unsigned>(bracket);
        auto [it, inserted] = bracketRanges.try_emplace(period, std::pair{bar.low, bar.high});
        if (!inserted) {
            it->second.first = std::min(it->second.first, bar.low);
            it->second.second = std::max(it->second.second, bar.high);
        }
        if (bar.sessionDay == latestSession &&
            minutesFromOpen < m_initialBalancePeriods * m_bracketMinutes) {
            if (!haveInitialBalance) {
                result.ibLow = bar.low;
                result.ibHigh = bar.high;
                haveInitialBalance = true;
            } else {
                result.ibLow = std::min(result.ibLow, bar.low);
                result.ibHigh = std::max(result.ibHigh, bar.high);
            }
        }
        if (bar.sessionDay == latestSession) {
            if (!haveOpen) { result.open = series[bar.index].open; haveOpen = true; }
            result.last = series[bar.index].close;
        }
    }
    if (bracketRanges.empty() || !std::isfinite(minPrice) || !std::isfinite(maxPrice)) return result;
    result.mid = (minPrice + maxPrice) * 0.5;

    const double span = std::max(0.0, maxPrice - minPrice);
    const double rowSize = std::max(configuredRowSize, span / 2000.0);
    std::map<std::int64_t, std::vector<unsigned>> rowPeriods;
    std::map<unsigned, unsigned> periodOrdinals;
    unsigned ordinal = 0;
    for (const auto& [period, range] : bracketRanges) {
        periodOrdinals.emplace(period, ordinal++);
        const auto low = static_cast<std::int64_t>(std::floor(range.first / rowSize));
        const auto high = static_cast<std::int64_t>(std::floor(range.second / rowSize));
        const auto boundedHigh = std::min(high, low + 2000);
        for (std::int64_t row = low; row <= boundedHigh; ++row)
            rowPeriods[row].push_back(periodOrdinals.at(period));
    }
    std::map<std::int64_t, double> rowVolumes;
    for (const BarInfo& bar : bars) {
        if (!include(bar.sessionDay)) continue;
        const Candle& candle = series[bar.index];
        if (const auto* levels = footprints.forCandle(candle.openTime); levels && !levels->empty()) {
            for (const FootprintLevel& level : *levels) {
                const double price = (level.lowPrice() + level.highPrice()) * 0.5;
                const double volume = level.total();
                if (!std::isfinite(price) || !std::isfinite(volume) || volume <= 0.0) continue;
                rowVolumes[static_cast<std::int64_t>(std::floor(price / rowSize))] += volume;
            }
        } else if (std::isfinite(candle.volume) && candle.volume > 0.0) {
            const auto low = static_cast<std::int64_t>(std::floor(candle.low / rowSize));
            const auto high = std::min(static_cast<std::int64_t>(std::floor(candle.high / rowSize)), low + 2000);
            const double perRow = candle.volume / static_cast<double>(std::max<std::int64_t>(1, high - low + 1));
            for (std::int64_t row = low; row <= high; ++row) rowVolumes[row] += perRow;
        }
    }
    result.rows.reserve(rowPeriods.size());
    std::vector<std::size_t> counts;
    counts.reserve(rowPeriods.size());
    for (auto& [index, periods] : rowPeriods) {
        std::sort(periods.begin(), periods.end());
        periods.erase(std::unique(periods.begin(), periods.end()), periods.end());
        const double low = static_cast<double>(index) * rowSize;
        const auto volume = rowVolumes.find(index);
        result.rows.push_back({low, low + rowSize, std::move(periods),
                               volume == rowVolumes.end() ? 0.0 : volume->second});
        counts.push_back(result.rows.back().periods.size());
    }
    if (result.rows.empty()) return result;

    const std::size_t pocIndex = static_cast<std::size_t>(std::max_element(counts.begin(), counts.end()) - counts.begin());
    result.poc = (result.rows[pocIndex].lowPrice + result.rows[pocIndex].highPrice) * 0.5;
    std::size_t totalTpos = std::accumulate(counts.begin(), counts.end(), std::size_t{0});
    const std::size_t target = static_cast<std::size_t>(std::ceil(totalTpos * (m_valueAreaPercent / 100.0f)));
    std::size_t covered = counts[pocIndex];
    std::size_t lowIndex = pocIndex, highIndex = pocIndex;
    while (covered < target && (lowIndex > 0 || highIndex + 1 < counts.size())) {
        const std::size_t below = lowIndex > 0 ? counts[lowIndex - 1] : 0;
        const std::size_t above = highIndex + 1 < counts.size() ? counts[highIndex + 1] : 0;
        if (above > below) { ++highIndex; covered += above; }
        else if (lowIndex > 0) { --lowIndex; covered += below; }
        else { ++highIndex; covered += above; }
    }
    result.val = result.rows[lowIndex].lowPrice;
    result.vah = result.rows[highIndex].highPrice;
    return result;
}

MarketProfile::BuildResult MarketProfile::buildFixedRange(const CandleSeries& series,
                                                            const FootprintView& footprints,
                                                            std::size_t first,
                                                            std::size_t last) const
{
    return build(series, footprints, first, last, true);
}

void MarketProfile::updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                                       std::size_t first, std::size_t last)
{
    if (series.empty() || first >= series.size()) {
        m_pending = {};
        m_hasPending = true;
        m_cachedFirst = m_cachedLast = m_cachedSize = 0;
        m_cachedRevision = series.revision();
        m_cachedFootprintRevision = footprints.revision();
        m_forceRebuild = false;
        return;
    }
    last = std::min(last, series.size() - 1);
    if (last < first) last = first;
    if (!m_forceRebuild && first == m_cachedFirst && last == m_cachedLast &&
        series.size() == m_cachedSize && series.revision() == m_cachedRevision &&
        footprints.revision() == m_cachedFootprintRevision &&
        series[first].openTime == m_cachedFirstTime && series[last].openTime == m_cachedLastTime) return;
    m_pending = build(series, footprints, first, last);
    m_hasPending = true;
    m_cachedFirst = first;
    m_cachedLast = last;
    m_cachedSize = series.size();
    m_cachedRevision = series.revision();
    m_cachedFootprintRevision = footprints.revision();
    m_cachedFirstTime = series[first].openTime;
    m_cachedLastTime = series[last].openTime;
    m_forceRebuild = false;
}

void MarketProfile::commitVisibleRange()
{
    if (!m_hasPending) return;
    m_rows = std::move(m_pending.rows);
    m_poc = m_pending.poc; m_vah = m_pending.vah; m_val = m_pending.val;
    m_ibHigh = m_pending.ibHigh; m_ibLow = m_pending.ibLow;
    m_open = m_pending.open; m_mid = m_pending.mid; m_last = m_pending.last;
    m_hasPending = false;
}

void MarketProfile::invalidate() noexcept
{
    OverlayIndicator::invalidate();
    m_forceRebuild = true;
}

} // namespace vc
