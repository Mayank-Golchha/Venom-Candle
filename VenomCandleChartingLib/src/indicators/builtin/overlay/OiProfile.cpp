#include "indicators/builtin/overlay/OiProfile.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>

namespace vc {
OiProfile::OiProfile(std::filesystem::path path) : m_settingsPath(std::move(path)) {
    addIntParam("Expiry (1=nearest, 0=all)", &m_expiryFilter, 0, 64);
    addIntParam("Refresh (seconds)", &m_refreshSeconds, 1, 300);
    loadSettings();
}
void OiProfile::loadSettings() {
    if (!m_settingsPath.empty()) { std::ifstream in(m_settingsPath); if (in) in >> m_expiryFilter >> m_refreshSeconds; }
    onSettingsChanged();
}
void OiProfile::saveSettings() const {
    if (m_settingsPath.empty()) return;
    std::error_code ec; std::filesystem::create_directories(m_settingsPath.parent_path(), ec);
    std::ofstream out(m_settingsPath, std::ios::trunc);
    if (out) out << m_expiryFilter << ' ' << m_refreshSeconds << '\n';
}
void OiProfile::onSettingsChanged() {
    m_expiryFilter=std::clamp(m_expiryFilter,0,64); m_refreshSeconds=std::clamp(m_refreshSeconds,1,300);
    invalidate(); saveSettings();
}
void OiProfile::setActiveSymbol(std::string_view symbol) {
    if (m_underlying!=symbol) { m_underlying.assign(symbol); invalidate(); }
}
void OiProfile::updateOptionChain(const CandleSeries&, const OptionChain& chain,
                                  std::string_view underlying, TimestampNs now) {
    if (m_lastUpdate && now-m_lastUpdate<static_cast<TimestampNs>(m_refreshSeconds)*1'000'000'000LL) return;
    std::string matched(underlying);
    auto expiries=chain.expiries(matched);
    if (expiries.empty()) {
        const auto symbolOf=[](const std::string& key) { const auto a=key.find(':'); const auto b=a==std::string::npos?std::string::npos:key.find(':',a+1); return key.substr(a==std::string::npos?0:a+1,b==std::string::npos?std::string::npos:b-a-1); };
        auto root=symbolOf(matched); if(auto p=root.find('-');p!=std::string::npos) root.resize(p);
        for(const auto& key:chain.underlyings()) { auto candidate=symbolOf(key); if(auto p=candidate.find('-');p!=std::string::npos) candidate.resize(p); if(candidate==root && !chain.expiries(key).empty()){matched=key;expiries=chain.expiries(key);break;} }
    }
    expiries.erase(std::remove_if(expiries.begin(),expiries.end(),[now](auto e){return e<=now;}),expiries.end());
    if(m_expiryFilter==1 && expiries.size()>1) expiries.resize(1);
    else if(m_expiryFilter>1) { const auto i=static_cast<std::size_t>(m_expiryFilter-2); if(i<expiries.size()) expiries={expiries[i]}; else expiries.clear(); }
    std::map<double,OiProfileLevel> byStrike;
    for(auto expiry:expiries) for(const auto& q:chain.snapshot(matched,expiry)) {
        if(!q.openInterest || !std::isfinite(*q.openInterest) || *q.openInterest<=0 || !(q.contract.strikePrice>0)) continue;
        auto& level=byStrike[q.contract.strikePrice]; level.strike=q.contract.strikePrice;
        (q.contract.right==OptionRight::Call?level.callOi:level.putOi)+=*q.openInterest;
    }
    m_levels.clear(); m_levels.reserve(byStrike.size());
    for(auto& [strike,level]:byStrike) { (void)strike; m_levels.push_back(level); }
    m_lastUpdate=now;
}
} // namespace vc
