#include "indicators/builtin/pane/CVD.h"
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include "data/CandleSeries.h"

namespace vc {
CVD::CVD() { addColorParam("Color", &m_color); }
bool CVD::drawSettingsUi() {
    bool changed = Indicator::drawSettingsUi();
    const char* modes[] = {"Line", "Candles"};
    if (ImGui::Combo("Display", &m_display, modes, 2)) { changed = true; invalidate(); }
    return changed;
}
void CVD::computeAll(const CandleSeries& series) {
    m_pendingLines.clear(); m_pendingBars.clear(); m_pendingCandles.clear();
    IndicatorLine line; line.color=m_color; line.lineWidth=1.8f; line.label="CVD";
    double cvd=0.0;
    for(std::size_t i=0;i<series.size();++i) {
        const auto& c=series[i]; cvd += c.bullish() ? c.volume : -c.volume;
        if(m_display==0) line.points.push_back({i,cvd});
        else {
            const double previous = cvd - (c.bullish() ? c.volume : -c.volume);
            const double delta = cvd - previous;
            m_pendingCandles.push_back({i, previous, std::max(previous, cvd),
                std::min(previous, cvd), cvd, delta >= 0.0 ? m_color : Color{0.92f,0.28f,0.30f,1.0f}});
        }
    }
    if(m_display==0 && !line.points.empty()) m_pendingLines.push_back(std::move(line));
}
void CVD::computeValueRange(double& lo,double& hi) const {
    lo=0; hi=0; for(const auto& b:bars()){lo=std::min(lo,b.value);hi=std::max(hi,b.value);}
    for(const auto& c:candles()){lo=std::min(lo,c.low);hi=std::max(hi,c.high);}
    for(const auto& l:lines()) for(const auto& p:l.points){lo=std::min(lo,p.value);hi=std::max(hi,p.value);}
    const double pad=std::max(1.0,(hi-lo)*.05); lo-=pad; hi+=pad;
}
void CVD::computeVisibleValueRange(std::size_t first,std::size_t last,double& lo,double& hi) const {
    lo=0; hi=0; for(const auto& b:bars()) if(b.index>=first&&b.index<=last){lo=std::min(lo,b.value);hi=std::max(hi,b.value);}
    for(const auto& c:candles()) if(c.index>=first&&c.index<=last){lo=std::min(lo,c.low);hi=std::max(hi,c.high);}
    for(const auto& l:lines()) for(const auto& p:l.points) if(p.index>=first&&p.index<=last){lo=std::min(lo,p.value);hi=std::max(hi,p.value);}
    const double pad=std::max(1.0,(hi-lo)*.05); lo-=pad; hi+=pad;
}
}
