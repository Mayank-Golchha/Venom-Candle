#include "charts/Chart.h"
#include "indicators/custom/PineScriptOverlayIndicator.h"
#include "indicators/custom/PineScriptPaneIndicator.h"
#include "pine/compiler.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>

namespace vc {

bool Chart::saveIndicatorTemplate(const std::filesystem::path& path) const
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    auto temporary = path;
    temporary += ".tmp";
    std::ofstream out(temporary, std::ios::trunc);
    if (!out) return false;
    std::size_t count = m_overlays.size() + m_annotations.size();
    for (const auto& pane : m_panes) count += pane.indicators().size();
    out << "VENOM_INDICATORS 2\n" << count << '\n';
    const auto write = [&](const Indicator& indicator, int kind, std::string_view pane, float height, bool visible) {
        std::string name(indicator.templateName());
        if (!m_indicatorRegistry.find(name) && name == "BollingerBands") name = "Bollinger Bands";
        std::ostringstream parameters;
        indicator.writeParameters(parameters);
        out << kind << ' ' << std::quoted(name) << ' ' << int(indicator.visible) << ' '
            << std::quoted(std::string(pane)) << ' ' << height << ' ' << int(visible) << ' '
            << std::quoted(parameters.str()) << ' ' << std::quoted(indicator.templateScript()) << '\n';
    };
    for (const auto& indicator : m_overlays) write(*indicator, 0, {}, 0, true);
    for (const auto& indicator : m_annotations) write(*indicator, 2, {}, 0, true);
    for (const auto& pane : m_panes)
        for (const auto& indicator : pane.indicators()) write(*indicator, 1, pane.name(), pane.heightPixels, pane.visible);
    out.close();
    if (!out) return false;
    std::filesystem::rename(temporary, path, ec);
    if (ec) {
        // Preserve the previous file on platforms that cannot replace it by rename.
        auto backup = path;
        backup += ".bak";
        std::error_code backupError;
        if (!std::filesystem::exists(path, backupError) || backupError ||
            std::filesystem::exists(backup, backupError)) return false;
        std::filesystem::rename(path, backup, backupError);
        if (backupError) return false;
        ec.clear();
        std::filesystem::rename(temporary, path, ec);
        if (ec) {
            std::error_code restoreError;
            std::filesystem::rename(backup, path, restoreError);
        } else {
            std::filesystem::remove(backup, backupError);
        }
    }
    return !ec;
}

bool Chart::loadIndicatorTemplate(const std::filesystem::path& path)
{
    struct Entry { int kind, visible, paneVisible; std::string name, pane, parameters, script; float height; std::shared_ptr<pine::Program> program; };
    std::ifstream in(path);
    std::string magic;
    int version = 0;
    std::size_t count = 0;
    if (!(in >> magic >> version >> count) || magic != "VENOM_INDICATORS" || (version != 1 && version != 2) || count > 512) return false;
    std::vector<Entry> entries(count);
    for (auto& entry : entries) {
        if (!(in >> entry.kind >> std::quoted(entry.name) >> entry.visible >> std::quoted(entry.pane)
              >> entry.height >> entry.paneVisible >> std::quoted(entry.parameters))) return false;
        if (version >= 2 && !(in >> std::quoted(entry.script))) return false;
        const auto* registration = m_indicatorRegistry.find(entry.name);
        const int registeredKind = registration ? (registration->kind == IndicatorKind::Overlay ? 0 :
            registration->kind == IndicatorKind::Pane ? 1 : 2) : -1;
        if (!std::isfinite(entry.height)) return false;
        if (!entry.script.empty()) {
            if (entry.kind != 0 && entry.kind != 1) return false;
            auto result = pine::compile(entry.script, entry.name);
            if (!result.program) return false;
            entry.program = std::move(result.program);
        } else if (!registration || registeredKind != entry.kind) return false;
        std::istringstream check(entry.parameters);
        std::size_t n = 0;
        if (!(check >> n) || n > 1024) return false;
        for (std::size_t i = 0; i < n; ++i) {
            std::string label; int type; double value;
            if (!(check >> std::quoted(label) >> type) || type < 0 || type > 4) return false;
            for (int j = 0; j < (type == 4 ? 4 : 1); ++j)
                if (!(check >> value) || !std::isfinite(value)) return false;
        }
    }
    m_overlays.clear(); m_annotations.clear(); m_panes.clear();
    for (const auto& entry : entries) {
        std::vector<const Indicator*> existing;
        for (const auto& p : m_panes) for (const auto& i : p.indicators()) existing.push_back(i.get());
        const auto oldOverlays = m_overlays.size(), oldAnnotations = m_annotations.size();
        Indicator* added = nullptr;
        if (entry.program) {
            if (entry.kind == 0) {
                added = &addOverlay<PineScriptOverlayIndicator>(entry.program, entry.name);
            } else {
                auto it = std::find_if(m_panes.begin(), m_panes.end(), [&](const auto& p) { return p.name() == entry.pane; });
                if (it == m_panes.end()) { createPane(entry.pane); it = std::prev(m_panes.end()); }
                it->heightPixels = std::clamp(entry.height, 60.0f, 2000.0f);
                it->visible = entry.paneVisible != 0;
                added = &it->addIndicator<PineScriptPaneIndicator>(entry.program, entry.name);
            }
            added->setTemplateScript(entry.script);
        } else {
        if (!addRegisteredIndicator(entry.name)) return false;
        if (entry.kind == 0 && m_overlays.size() > oldOverlays) added = m_overlays.back().get();
        if (entry.kind == 2 && m_annotations.size() > oldAnnotations) added = m_annotations.back().get();
        if (entry.kind == 1) {
            std::unique_ptr<PaneIndicator> moved;
            for (auto& pane : m_panes) {
                const auto items = pane.indicators();
                for (std::size_t i = 0; i < items.size(); ++i)
                    if (std::find(existing.begin(), existing.end(), items[i].get()) == existing.end()) {
                        moved = pane.takeIndicator(i); break;
                    }
                if (moved) break;
            }
            if (moved) {
                added = moved.get();
                auto it = std::find_if(m_panes.begin(), m_panes.end(), [&](const auto& p) { return p.name() == entry.pane; });
                if (it == m_panes.end()) { createPane(entry.pane); it = std::prev(m_panes.end()); }
                it->heightPixels = std::clamp(entry.height, 60.0f, 2000.0f); it->visible = entry.paneVisible != 0;
                it->appendIndicator(std::move(moved));
            }
        }
        }
        if (!added) return false;
        std::istringstream parameters(entry.parameters);
        if (!added->readParameters(parameters)) return false;
        added->visible = entry.visible != 0;
    }
    m_panes.erase(std::remove_if(m_panes.begin(), m_panes.end(), [](const auto& p) { return p.empty(); }), m_panes.end());
    notifyOptionChainDemandChanged();
    return true;
}


} // namespace vc
