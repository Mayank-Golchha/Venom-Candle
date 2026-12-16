#include "layout/LayoutManager.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace vc {

LayoutManager::Panel& LayoutManager::addPanel(std::string id, std::string chartId, ChartPanelType type)
{
    if (id.empty()) throw std::invalid_argument("panel id must not be empty");
    if (find(id) != nullptr) throw std::invalid_argument("panel id must be unique");
    Panel panel;
    panel.id = std::move(id);
    panel.chartId = std::move(chartId);
    panel.type = type;
    m_panels.push_back(std::move(panel));
    m_visibleCount = std::min(slotCount(m_preset), m_panels.size());
    for (std::size_t i = 0; i < m_panels.size(); ++i) m_panels[i].visible = i < m_visibleCount;
    return m_panels.back();
}

bool LayoutManager::removePanel(std::string_view id)
{
    const auto it = std::find_if(m_panels.begin(), m_panels.end(),
        [id](const Panel& panel) { return panel.id == id; });
    if (it == m_panels.end()) return false;
    m_panels.erase(it);
    m_visibleCount = std::min(slotCount(m_preset), m_panels.size());
    for (std::size_t i = 0; i < m_panels.size(); ++i) m_panels[i].visible = i < m_visibleCount;
    return true;
}

bool LayoutManager::setPanelType(std::string_view id, ChartPanelType type)
{
    Panel* panel = find(id);
    if (!panel) return false;
    panel->type = type;
    return true;
}

void LayoutManager::setPreset(LayoutPreset preset)
{
    if (m_preset != preset) {
        m_dragSplitterId = -1;
        m_dragHorizontalSplitterId = -1;
    }
    m_preset = preset;
    const std::size_t count = slotCount(preset);
    ensureSlots(count);
    m_visibleCount = std::min(count, m_panels.size());
    for (std::size_t i = 0; i < m_panels.size(); ++i) m_panels[i].visible = i < m_visibleCount;
}

void LayoutManager::arrange(const Rect& content)
{
    for (auto& panel : m_panels) panel.bounds = {};
    if (content.empty() || m_visibleCount == 0) return;
    const double firstColumnW = content.w * m_columnSplit;
    const double secondColumnW = content.w * (m_fiveColumnSplits[1] - m_fiveColumnSplits[0]);
    const double firstFiveColumnW = content.w * m_fiveColumnSplits[0];
    const auto set = [&](std::size_t index, double x, double y, double w, double h) {
        if (index < m_visibleCount) m_panels[index].bounds = {x, y, w, h};
    };
    switch (m_preset) {
    case LayoutPreset::OnePanel:
        set(0, content.x, content.y, content.w, content.h); break;
    case LayoutPreset::TwoHorizontal: // side-by-side panels
        set(0, content.x, content.y, firstColumnW, content.h);
        set(1, content.x + firstColumnW, content.y, content.w - firstColumnW, content.h); break;
    case LayoutPreset::TwoVertical: // stacked panels
        set(0, content.x, content.y, content.w, content.h * m_twoRowSplit);
        set(1, content.x, content.y + content.h * m_twoRowSplit, content.w,
            content.h * (1.0 - m_twoRowSplit)); break;
    case LayoutPreset::ThreeLeft:
        set(0, content.x, content.y, firstColumnW, content.h);
        set(1, content.x + firstColumnW, content.y, content.w - firstColumnW,
            content.h * m_threeLeftRowSplit);
        set(2, content.x + firstColumnW, content.y + content.h * m_threeLeftRowSplit,
            content.w - firstColumnW, content.h * (1.0 - m_threeLeftRowSplit)); break;
    case LayoutPreset::ThreeTop:
        set(0, content.x, content.y, content.w, content.h * m_lowerRowSplit);
        set(1, content.x, content.y + content.h * m_lowerRowSplit,
            firstColumnW, content.h * (1.0 - m_lowerRowSplit));
        set(2, content.x + firstColumnW, content.y + content.h * m_lowerRowSplit,
            content.w - firstColumnW, content.h * (1.0 - m_lowerRowSplit)); break;
    case LayoutPreset::FourPanelGrid:
        set(0, content.x, content.y, firstColumnW, content.h * m_fourRowSplits[0]);
        set(1, content.x + firstColumnW, content.y, content.w - firstColumnW,
            content.h * m_fourRowSplits[1]);
        set(2, content.x, content.y + content.h * m_fourRowSplits[0],
            firstColumnW, content.h * (1.0 - m_fourRowSplits[0]));
        set(3, content.x + firstColumnW, content.y + content.h * m_fourRowSplits[1],
            content.w - firstColumnW, content.h * (1.0 - m_fourRowSplits[1])); break;
    case LayoutPreset::FiveLeftTall: {
        set(0, content.x, content.y, firstFiveColumnW, content.h);
        set(1, content.x + firstFiveColumnW, content.y, secondColumnW,
            content.h * m_fiveRowSplits[0]);
        set(2, content.x + content.w * m_fiveColumnSplits[1], content.y,
            content.w * (1.0 - m_fiveColumnSplits[1]), content.h * m_fiveRowSplits[1]);
        set(3, content.x + firstFiveColumnW, content.y + content.h * m_fiveRowSplits[0],
            secondColumnW, content.h * (1.0 - m_fiveRowSplits[0]));
        set(4, content.x + content.w * m_fiveColumnSplits[1],
            content.y + content.h * m_fiveRowSplits[1],
            content.w * (1.0 - m_fiveColumnSplits[1]), content.h * (1.0 - m_fiveRowSplits[1]));
        break;
    }
    case LayoutPreset::FiveRightTall: {
        set(0, content.x, content.y, firstFiveColumnW, content.h * m_fiveRowSplits[0]);
        set(1, content.x + firstFiveColumnW, content.y, secondColumnW, content.h * m_fiveRowSplits[1]);
        set(2, content.x, content.y + content.h * m_fiveRowSplits[0], firstFiveColumnW,
            content.h * (1.0 - m_fiveRowSplits[0]));
        set(3, content.x + firstFiveColumnW, content.y + content.h * m_fiveRowSplits[1],
            secondColumnW, content.h * (1.0 - m_fiveRowSplits[1]));
        set(4, content.x + content.w * m_fiveColumnSplits[1], content.y,
            content.w * (1.0 - m_fiveColumnSplits[1]), content.h);
        break;
    }
    }
}

std::vector<LayoutManager::VerticalSplitter> LayoutManager::verticalSplitters(const Rect& content) const
{
    std::vector<VerticalSplitter> splitters;
    if (content.empty()) return splitters;
    switch (m_preset) {
    case LayoutPreset::TwoHorizontal:
    case LayoutPreset::ThreeLeft:
    case LayoutPreset::FourPanelGrid:
        splitters.push_back({0, content.x + content.w * m_columnSplit, content.y, content.bottom()});
        break;
    case LayoutPreset::ThreeTop: {
        const double rowTop = content.y + content.h * m_lowerRowSplit;
        splitters.push_back({0, content.x + content.w * m_columnSplit, rowTop, content.bottom()});
        break;
    }
    case LayoutPreset::FiveLeftTall:
    case LayoutPreset::FiveRightTall:
        splitters.push_back({0, content.x + content.w * m_fiveColumnSplits[0], content.y, content.bottom()});
        splitters.push_back({1, content.x + content.w * m_fiveColumnSplits[1], content.y, content.bottom()});
        break;
    case LayoutPreset::OnePanel:
    case LayoutPreset::TwoVertical:
        break;
    }
    return splitters;
}

int LayoutManager::hoveredVerticalSplitter(double x, double y, const Rect& content) const
{
    constexpr double hitRadius = 8.0;
    for (const auto& splitter : verticalSplitters(content)) {
        if (y >= splitter.top - hitRadius && y <= splitter.bottom + hitRadius
            && std::abs(x - splitter.x) <= hitRadius) return splitter.id;
    }
    return -1;
}

bool LayoutManager::handleVerticalSplitter(double x, double y, bool pressed, bool held, bool released,
                                           const Rect& content)
{
    if (draggingHorizontalSplitter()) return false;
    if (content.empty()) {
        m_dragSplitterId = -1;
        return false;
    }
    const int hovered = hoveredVerticalSplitter(x, y, content);
    if (m_dragSplitterId >= 0) {
        if (released || !held) {
            m_dragSplitterId = -1;
            return true;
        }
    } else if (pressed && hovered >= 0) {
        m_dragSplitterId = hovered;
    } else {
        return hovered >= 0;
    }

    const double minColumnWidth = std::min(180.0, content.w * 0.25);
    const double relativeX = std::clamp(x - content.x, minColumnWidth, content.w - minColumnWidth);
    const double ratio = relativeX / content.w;
    switch (m_preset) {
    case LayoutPreset::TwoHorizontal:
    case LayoutPreset::ThreeLeft:
    case LayoutPreset::FourPanelGrid:
        m_columnSplit = ratio;
        break;
    case LayoutPreset::ThreeTop:
        m_columnSplit = ratio;
        break;
    case LayoutPreset::FiveLeftTall:
    case LayoutPreset::FiveRightTall: {
        const double minRatio = minColumnWidth / content.w;
        if (m_dragSplitterId == 0) {
            const double maxRatio = m_fiveColumnSplits[1] - minRatio;
            m_fiveColumnSplits[0] = std::clamp(ratio, minRatio, maxRatio);
        } else {
            const double minRatioAfterFirst = m_fiveColumnSplits[0] + minRatio;
            m_fiveColumnSplits[1] = std::clamp(ratio, minRatioAfterFirst, 1.0 - minRatio);
        }
        break;
    }
    case LayoutPreset::OnePanel:
    case LayoutPreset::TwoVertical:
        m_dragSplitterId = -1;
        return false;
    }
    return true;
}

std::vector<LayoutManager::HorizontalSplitter> LayoutManager::horizontalSplitters(const Rect& content) const
{
    std::vector<HorizontalSplitter> splitters;
    if (content.empty()) return splitters;
    switch (m_preset) {
    case LayoutPreset::TwoVertical:
        splitters.push_back({0, content.y + content.h * m_twoRowSplit, content.x, content.right()});
        break;
    case LayoutPreset::ThreeLeft: {
        const double rightColumnX = content.x + content.w * m_columnSplit;
        splitters.push_back({0, content.y + content.h * m_threeLeftRowSplit,
                             rightColumnX, content.right()});
        break;
    }
    case LayoutPreset::ThreeTop:
        splitters.push_back({0, content.y + content.h * m_lowerRowSplit, content.x, content.right()});
        break;
    case LayoutPreset::FourPanelGrid: {
        const double columnX = content.x + content.w * m_columnSplit;
        splitters.push_back({0, content.y + content.h * m_fourRowSplits[0], content.x, columnX});
        splitters.push_back({1, content.y + content.h * m_fourRowSplits[1], columnX, content.right()});
        break;
    }
    case LayoutPreset::FiveLeftTall: {
        const double middleLeft = content.x + content.w * m_fiveColumnSplits[0];
        const double rightLeft = content.x + content.w * m_fiveColumnSplits[1];
        splitters.push_back({0, content.y + content.h * m_fiveRowSplits[0], middleLeft, rightLeft});
        splitters.push_back({1, content.y + content.h * m_fiveRowSplits[1], rightLeft, content.right()});
        break;
    }
    case LayoutPreset::FiveRightTall: {
        const double middleLeft = content.x + content.w * m_fiveColumnSplits[0];
        const double rightLeft = content.x + content.w * m_fiveColumnSplits[1];
        splitters.push_back({0, content.y + content.h * m_fiveRowSplits[0], content.x, middleLeft});
        splitters.push_back({1, content.y + content.h * m_fiveRowSplits[1], middleLeft, rightLeft});
        break;
    }
    case LayoutPreset::OnePanel:
    case LayoutPreset::TwoHorizontal:
        break;
    }
    return splitters;
}

int LayoutManager::hoveredHorizontalSplitter(double x, double y, const Rect& content) const
{
    constexpr double hitRadius = 8.0;
    for (const auto& splitter : horizontalSplitters(content)) {
        if (x >= splitter.left - hitRadius && x <= splitter.right + hitRadius
            && std::abs(y - splitter.y) <= hitRadius) return splitter.id;
    }
    return -1;
}

bool LayoutManager::handleHorizontalSplitter(double x, double y, bool pressed, bool held, bool released,
                                             const Rect& content)
{
    if (draggingVerticalSplitter()) return false;
    if (content.empty()) {
        m_dragHorizontalSplitterId = -1;
        return false;
    }
    const int hovered = hoveredHorizontalSplitter(x, y, content);
    if (m_dragHorizontalSplitterId >= 0) {
        if (released || !held) {
            m_dragHorizontalSplitterId = -1;
            return true;
        }
    } else if (pressed && hovered >= 0) {
        m_dragHorizontalSplitterId = hovered;
    } else {
        return hovered >= 0;
    }

    const double minRowHeight = std::min(120.0, content.h * 0.25);
    const double relativeY = std::clamp(y - content.y, minRowHeight, content.h - minRowHeight);
    const double ratio = relativeY / content.h;
    switch (m_preset) {
    case LayoutPreset::TwoVertical:
        m_twoRowSplit = ratio;
        break;
    case LayoutPreset::ThreeLeft:
        m_threeLeftRowSplit = ratio;
        break;
    case LayoutPreset::ThreeTop:
        m_lowerRowSplit = ratio;
        break;
    case LayoutPreset::FourPanelGrid:
        m_fourRowSplits[m_dragHorizontalSplitterId] = ratio;
        break;
    case LayoutPreset::FiveLeftTall:
    case LayoutPreset::FiveRightTall:
        m_fiveRowSplits[m_dragHorizontalSplitterId] = ratio;
        break;
    case LayoutPreset::OnePanel:
    case LayoutPreset::TwoHorizontal:
        m_dragHorizontalSplitterId = -1;
        return false;
    }
    return true;
}

const LayoutManager::Panel* LayoutManager::panelAt(double x, double y) const noexcept
{
    for (const auto& panel : m_panels)
        if (panel.visible && panel.bounds.contains(x, y)) return &panel;
    return nullptr;
}

LayoutManager::Panel* LayoutManager::find(std::string_view id) noexcept
{
    const auto it = std::find_if(m_panels.begin(), m_panels.end(),
        [id](const Panel& panel) { return panel.id == id; });
    return it == m_panels.end() ? nullptr : &*it;
}

const LayoutManager::Panel* LayoutManager::find(std::string_view id) const noexcept
{
    const auto it = std::find_if(m_panels.begin(), m_panels.end(),
        [id](const Panel& panel) { return panel.id == id; });
    return it == m_panels.end() ? nullptr : &*it;
}

std::size_t LayoutManager::slotCount(LayoutPreset preset) noexcept
{
    switch (preset) {
    case LayoutPreset::OnePanel: return 1;
    case LayoutPreset::TwoHorizontal:
    case LayoutPreset::TwoVertical: return 2;
    case LayoutPreset::ThreeLeft:
    case LayoutPreset::ThreeTop: return 3;
    case LayoutPreset::FourPanelGrid: return 4;
    case LayoutPreset::FiveLeftTall:
    case LayoutPreset::FiveRightTall: return 5;
    }
    return 1;
}

void LayoutManager::ensureSlots(std::size_t count)
{
    while (m_panels.size() < count) {
        std::string id;
        do { id = "panel-" + std::to_string(m_nextDefaultId++); }
        while (find(id) != nullptr);
        Panel panel;
        panel.id = id;
        panel.chartId = id;
        panel.type = ChartPanelType::Price;
        m_panels.push_back(std::move(panel));
    }
}

} // namespace vc
