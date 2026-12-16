#include "tools/ToolManager.h"

#include <algorithm>
#include <cmath>

#include "tools/DrawingPrimitives.h"
#include "ui/ChartToolIcons.h"

namespace vc::tools {

Drawing* DrawingDocument::add(std::unique_ptr<Drawing> drawing, std::string kind)
{
    if (!drawing) return nullptr;
    drawing->setStyle(m_creationColor, m_creationWidth);
    drawing->locked = m_locked;
    drawing->setIdentity("drawing-" + std::to_string(m_nextDrawingId++),
                         kind.empty() ? "unknown" : std::move(kind));
    Drawing* result = drawing.get();
    m_drawings.push_back(std::move(drawing));
    return result;
}

std::size_t DrawingDocument::nearestIndex(ImVec2 screen, const Chart& chart, double maxDistance) const
{
    std::size_t nearest = m_drawings.size();
    double distance = maxDistance;
    for (std::size_t i = 0; i < m_drawings.size(); ++i) {
        if (m_drawings[i]->locked) continue;
        const double candidate = m_drawings[i]->hitDistance(screen, chart);
        if (candidate < distance) { distance = candidate; nearest = i; }
    }
    return nearest;
}

Drawing* DrawingDocument::at(std::size_t index) noexcept
{ return index < m_drawings.size() ? m_drawings[index].get() : nullptr; }
const Drawing* DrawingDocument::at(std::size_t index) const noexcept
{ return index < m_drawings.size() ? m_drawings[index].get() : nullptr; }

void DrawingDocument::eraseNearest(ImVec2 screen, const Chart& chart, double maxDistance)
{
    std::size_t nearest = m_drawings.size();
    double distance = maxDistance;
    for (std::size_t i = 0; i < m_drawings.size(); ++i) {
        if (m_drawings[i]->locked) continue;
        const double candidate = m_drawings[i]->hitDistance(screen, chart);
        if (candidate < distance) { distance = candidate; nearest = i; }
    }
    if (nearest < m_drawings.size()) m_drawings.erase(m_drawings.begin() + static_cast<std::ptrdiff_t>(nearest));
}

void DrawingDocument::erase(std::size_t index)
{
    if (index < m_drawings.size()) m_drawings.erase(m_drawings.begin() + static_cast<std::ptrdiff_t>(index));
}

bool DrawingDocument::eraseById(std::string_view id)
{
    const auto found = std::find_if(m_drawings.begin(), m_drawings.end(), [id](const auto& drawing) {
        return drawing->id() == id;
    });
    if (found == m_drawings.end()) return false;
    m_drawings.erase(found);
    return true;
}

Drawing* DrawingDocument::findById(std::string_view id) noexcept
{
    for (const auto& drawing : m_drawings) if (drawing->id() == id) return drawing.get();
    return nullptr;
}

const Drawing* DrawingDocument::findById(std::string_view id) const noexcept
{
    for (const auto& drawing : m_drawings) if (drawing->id() == id) return drawing.get();
    return nullptr;
}

void DrawingDocument::setLocked(bool locked) noexcept
{
    m_locked = locked;
    for (const auto& drawing : m_drawings) drawing->locked = locked;
}

void DrawingDocument::draw(ImDrawList* drawList, const Chart& chart,
                           const ChartLayout& layout) const
{
    for (const auto& drawing : m_drawings) drawing->draw(drawList, chart, layout);
}

ToolManager::ToolManager()
{
    icons::registerChartToolIcons();
    registerBuiltinTools(*this);
}

void ToolManager::setDrawingDocument(DrawingDocument& document) noexcept
{
    if (m_drawings == &document) return;
    m_drawings = &document;
    m_selectedIndex.reset();
    m_hoverIndex.reset();
    m_positionDragIndex.reset();
    m_pointerCaptured = false;
}

bool ToolManager::registerTool(ToolDescriptor descriptor, ToolFactory factory)
{
    if (descriptor.id.empty() || descriptor.iconId.empty() || !factory || find(descriptor.id)) return false;
    if (icons::iconMarkup(descriptor.iconId).has_value() == false) return false;
    if (!descriptor.parentId.empty() && !find(descriptor.parentId)) return false;
    const std::string id = descriptor.id;
    RegisteredTool tool{descriptor, std::move(factory), {}};
    tool.instance = tool.factory();
    if (!tool.instance) return false;
    m_descriptors.push_back(std::move(descriptor));
    m_tools.emplace(id, std::move(tool));
    Style initial;
    if (id == "trend-line" || id == "ray" || id == "extended-line" || id == "trend-angle") initial.color = {0.45f, 0.7f, 0.95f, 1.0f};
    else if (id == "fibonacci") initial.color = {0.85f, 0.68f, 0.38f, 1.0f};
    else if (id == "long-short") initial.color = {0.2f, 0.72f, 0.48f, 1.0f};
    else if (id == "short-position") initial.color = {0.88f, 0.34f, 0.38f, 1.0f};
    else if (id == "date-price-range" || id == "volume-profile") initial.color = {0.45f, 0.62f, 0.82f, 1.0f};
    else if (id == "anchored-vwap") initial.color = {0.95f, 0.65f, 0.25f, 1.0f};
    else if (id == "flag") initial.color = {0.88f, 0.36f, 0.39f, 1.0f};
    else if (id == "horizontal-line" || id == "horizontal-ray" || id == "vertical-line" || id == "cross-line") initial.color = {0.92f, 0.78f, 0.34f, 1.0f};
    m_styles.emplace(id, initial);
    return true;
}

ToolManager::RegisteredTool* ToolManager::find(std::string_view id) noexcept
{
    const auto it = m_tools.find(std::string(id));
    return it == m_tools.end() ? nullptr : &it->second;
}

const ToolManager::RegisteredTool* ToolManager::find(std::string_view id) const noexcept
{
    const auto it = m_tools.find(std::string(id));
    return it == m_tools.end() ? nullptr : &it->second;
}

std::vector<const ToolDescriptor*> ToolManager::childrenOf(std::string_view parentId) const
{
    std::vector<const ToolDescriptor*> result;
    for (const auto& descriptor : m_descriptors) {
        if (descriptor.parentId == parentId) result.push_back(&descriptor);
    }
    return result;
}

bool ToolManager::activate(std::string_view id)
{
    RegisteredTool* tool = find(id);
    if (!tool) return false;
    switch (tool->descriptor.role) {
    case ToolRole::ToggleSnap:
        m_snapEnabled = !m_snapEnabled;
        return true;
    case ToolRole::ToggleSync:
        m_syncEnabled = !m_syncEnabled;
        return true;
    case ToolRole::ToggleLock:
        m_allDrawingsLocked = !m_allDrawingsLocked;
        m_drawings->setLocked(m_allDrawingsLocked);
        return true;
    case ToolRole::Selection:
    case ToolRole::Drawing:
        if (m_activeId != id) {
            if (RegisteredTool* active = find(m_activeId)) active->instance->cancel();
            m_activeId = std::string(id);
            m_pointerCaptured = false;
        }
        return true;
    }
    return false;
}

bool ToolManager::blocksForActiveTool() const noexcept
{
    const RegisteredTool* active = find(m_activeId);
    return active != nullptr && active->descriptor.role == ToolRole::Drawing;
}

ToolPointer ToolManager::makePointer(const Chart& chart, const ChartLayout& layout,
                                     const InputState& input) const
{
    ToolPointer pointer;
    pointer.screen = {static_cast<float>(input.mouseX), static_cast<float>(input.mouseY)};
    pointer.insidePlot = layout.plot.contains(input.mouseX, input.mouseY);
    pointer.chart.index = chart.viewport().indexAtX(input.mouseX);
    pointer.chart.price = chart.viewport().priceAtY(input.mouseY);
    return pointer;
}

void ToolManager::snapPoint(const Chart& chart, ToolPointer& pointer) const
{
    const auto& series = chart.series();
    if (!m_snapEnabled || series.empty()) return;
    const std::size_t index = static_cast<std::size_t>(std::clamp(
        std::llround(pointer.chart.index), 0LL, static_cast<long long>(series.size() - 1)));
    pointer.chart.index = static_cast<double>(index);
    const Candle& candle = series[index];
    const double values[] = {candle.open, candle.high, candle.low, candle.close};
    double nearest = values[0];
    double distance = std::abs(chart.viewport().yForPrice(nearest) - pointer.screen.y);
    for (std::size_t i = 1; i < 4; ++i) {
        const double value = values[i];
        const double next = std::abs(chart.viewport().yForPrice(value) - pointer.screen.y);
        if (next < distance) { nearest = value; distance = next; }
    }
    pointer.chart.price = nearest;
}

void ToolManager::processInput(Chart& chart, const ChartLayout& layout,
                               const InputState& input)
{
    if (!input.mouseDown[0] && !input.mouseClicked[0]) m_suppressChartInteraction = false;
    RegisteredTool* active = find(m_activeId);
    if (!active) return;
    ToolPointer pointer = makePointer(chart, layout, input);
    if (active->descriptor.role == ToolRole::Selection) {
        if (m_positionDragIndex) {
            auto* position = dynamic_cast<RangeDrawing*>(m_drawings->at(*m_positionDragIndex));
            if (position) {
                position->updatePositionDrag(pointer.chart);
                m_suppressChartInteraction = true;
                if (input.mouseReleased[0] || !input.mouseDown[0]) {
                    position->endPositionDrag();
                    m_positionDragIndex.reset();
                    m_suppressChartInteraction = false;
                }
            } else {
                m_positionDragIndex.reset();
            }
            return;
        }
        if (!input.wantsMouse && pointer.insidePlot) {
            const std::size_t hover = m_drawings->nearestIndex(pointer.screen, chart);
            m_hoverIndex = hover < m_drawings->size() ? std::optional<std::size_t>(hover) : std::nullopt;
        } else {
            m_hoverIndex.reset();
        }
        if (!input.wantsMouse && input.mouseClicked[0]) {
            const std::size_t nearest = pointer.insidePlot
                ? m_drawings->nearestIndex(pointer.screen, chart)
                : m_drawings->size();
            m_selectedIndex = nearest < m_drawings->size()
                ? std::optional<std::size_t>(nearest)
                : std::nullopt;
            m_selectionScreen = pointer.screen;
            if (m_selectedIndex) {
                if (auto* position = dynamic_cast<RangeDrawing*>(m_drawings->at(*m_selectedIndex))) {
                    if (position->beginPositionDrag(pointer.screen, chart) != RangeDrawing::PositionHandle::None) {
                        m_positionDragIndex = m_selectedIndex;
                        m_suppressChartInteraction = true;
                    }
                }
            }
        }
        return;
    }
    if (active->descriptor.role != ToolRole::Drawing) return;
    if (!input.wantsMouse && pointer.insidePlot && input.mouseClicked[1]) {
        activate("cursor");
        return;
    }
    const Style style = activeStyle();
    m_drawings->setCreationStyle(style.color, style.width);
    if (input.mouseClicked[0] && pointer.insidePlot) m_selectedIndex.reset();
    if (m_pointerCaptured || input.mouseReleased[0]) {
        pointer.screen.x = std::clamp(pointer.screen.x, static_cast<float>(layout.plot.x), static_cast<float>(layout.plot.right()));
        pointer.screen.y = std::clamp(pointer.screen.y, static_cast<float>(layout.plot.y), static_cast<float>(layout.plot.bottom()));
        pointer.chart.index = chart.viewport().indexAtX(pointer.screen.x);
        pointer.chart.price = chart.viewport().priceAtY(pointer.screen.y);
    }
    snapPoint(chart, pointer);
    ToolContext context{chart, *this, *m_drawings};
    const std::size_t drawingsBefore = m_drawings->size();

    if (!input.wantsMouse && pointer.insidePlot && input.mouseClicked[0]) {
        active->instance->pointerDown(context, pointer);
        m_pointerCaptured = true;
    }
    if (!input.wantsMouse && pointer.insidePlot && (input.mouseDown[0] || !m_pointerCaptured)) {
        active->instance->pointerMove(context, pointer);
    }
    if (m_pointerCaptured && input.mouseReleased[0]) {
        active->instance->pointerUp(context, pointer);
        m_pointerCaptured = false;
    }
    if (!input.wantsMouse && pointer.insidePlot && input.doubleClicked) {
        active->instance->doubleClick(context, pointer);
    }
    if (m_drawings->size() > drawingsBefore) {
        for (std::size_t i = drawingsBefore; i < m_drawings->size(); ++i)
            if (Drawing* drawing = m_drawings->at(i)) drawing->setIdentity(drawing->id(), active->descriptor.id);
    }
    if (!active->descriptor.sticky && m_drawings->size() > drawingsBefore) {
        m_selectedIndex = m_drawings->size() - 1;
        m_selectionScreen = pointer.screen;
        completeActiveTool();
    }
    else if (active->descriptor.completeOnClick && input.mouseClicked[0] && !active->descriptor.sticky) completeActiveTool();
}

void ToolManager::completeActiveTool()
{
    const RegisteredTool* active = find(m_activeId);
    if (!active || active->descriptor.sticky || active->descriptor.role != ToolRole::Drawing) return;
    m_suppressChartInteraction = true;
    activate("cursor");
}

Drawing* ToolManager::selectedDrawing() noexcept
{ return m_selectedIndex ? m_drawings->at(*m_selectedIndex) : nullptr; }
const Drawing* ToolManager::selectedDrawing() const noexcept
{ return m_selectedIndex ? m_drawings->at(*m_selectedIndex) : nullptr; }
ToolManager::Style ToolManager::activeStyle() const
{
    const auto it = m_styles.find(m_activeId);
    return it == m_styles.end() ? Style{} : it->second;
}
void ToolManager::setActiveColor(Color color)
{
    auto& style = m_styles[m_activeId]; style.color = color;
    if (Drawing* drawing = selectedDrawing()) drawing->setStyle(color, drawing->styleWidth());
}
void ToolManager::setActiveWidth(float width)
{
    auto& style = m_styles[m_activeId]; style.width = std::clamp(width, 0.5f, 6.0f);
    if (Drawing* drawing = selectedDrawing()) drawing->setStyle(drawing->styleColor(), style.width);
}

void ToolManager::deleteSelected()
{
    if (!m_selectedIndex) return;
    m_drawings->erase(*m_selectedIndex);
    m_selectedIndex.reset();
    m_hoverIndex.reset();
}

void ToolManager::draw(ImDrawList* drawList, const Chart& chart,
                       const ChartLayout& layout) const
{
    if (!drawList) return;
    drawList->PushClipRect({static_cast<float>(layout.plot.x), static_cast<float>(layout.plot.y)},
                           {static_cast<float>(layout.plot.right()), static_cast<float>(layout.plot.bottom())}, true);
    m_drawings->draw(drawList, chart, layout);
    const auto drawHandles = [&](std::optional<std::size_t> index, bool hovered) {
        if (!index || *index >= m_drawings->size()) return;
        if (const auto* position = dynamic_cast<const RangeDrawing*>(m_drawings->at(*index)))
            position->drawPositionHandles(drawList, chart, hovered);
    };
    drawHandles(m_selectedIndex, false);
    if (m_hoverIndex != m_selectedIndex) drawHandles(m_hoverIndex, true);
    if (const RegisteredTool* active = find(m_activeId)) {
        active->instance->drawPreview(drawList, chart, layout);
    }
    drawList->PopClipRect();
}

void ToolManager::zoomAt(Chart& chart, double x, double y, double factor) const
{
    chart.viewport().zoomTimeAt(x, factor);
    chart.viewport().zoomPriceAt(y, factor);
}

} // namespace vc::tools
