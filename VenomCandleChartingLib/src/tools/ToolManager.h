#pragma once

#include <string>
#include <string_view>
#include <optional>
#include <unordered_map>
#include <vector>

#include "tools/Tool.h"
#include "ui/InputState.h"

namespace vc::tools {

class ToolManager {
public:
    struct Style { Color color{0.72f, 0.79f, 0.9f, 1.0f}; float width = 2.0f; };
    ToolManager();

    // Extension point: register a descriptor, an optional submenu parent, and
    // a factory for its independent interaction state.
    bool registerTool(ToolDescriptor descriptor, ToolFactory factory);
    bool activate(std::string_view id);
    void processInput(Chart& chart, const ChartLayout& layout, const InputState& input);
    void draw(ImDrawList* drawList, const Chart& chart, const ChartLayout& layout) const;

    [[nodiscard]] const std::vector<ToolDescriptor>& descriptors() const noexcept { return m_descriptors; }
    [[nodiscard]] std::vector<const ToolDescriptor*> childrenOf(std::string_view parentId) const;
    [[nodiscard]] std::string_view activeId() const noexcept { return m_activeId; }
    [[nodiscard]] bool blocksChartInteraction() const noexcept
    { return m_suppressChartInteraction || blocksForActiveTool(); }
    [[nodiscard]] bool snapEnabled() const noexcept { return m_snapEnabled; }
    [[nodiscard]] bool syncEnabled() const noexcept { return m_syncEnabled; }
    [[nodiscard]] bool drawingsLocked() const noexcept { return m_allDrawingsLocked; }
    [[nodiscard]] DrawingDocument& drawings() noexcept { return *m_drawings; }
    void setDrawingDocument(DrawingDocument& document) noexcept;
    [[nodiscard]] Drawing* selectedDrawing() noexcept;
    [[nodiscard]] const Drawing* selectedDrawing() const noexcept;
    [[nodiscard]] ImVec2 selectionScreen() const noexcept { return m_selectionScreen; }
    [[nodiscard]] Style activeStyle() const;
    void setActiveColor(Color color);
    void setActiveWidth(float width);
    void clearSelection() noexcept { m_selectedIndex.reset(); }
    void deleteSelected();

    void zoomAt(Chart& chart, double x, double y, double factor) const;
    void completeActiveTool();

private:
    [[nodiscard]] bool blocksForActiveTool() const noexcept;
    struct RegisteredTool {
        ToolDescriptor descriptor;
        ToolFactory factory;
        std::unique_ptr<ChartTool> instance;
    };

    [[nodiscard]] RegisteredTool* find(std::string_view id) noexcept;
    [[nodiscard]] const RegisteredTool* find(std::string_view id) const noexcept;
    [[nodiscard]] ToolPointer makePointer(const Chart& chart, const ChartLayout& layout,
                                          const InputState& input) const;
    void snapPoint(const Chart& chart, ToolPointer& pointer) const;

    std::vector<ToolDescriptor> m_descriptors;
    std::unordered_map<std::string, RegisteredTool> m_tools;
    std::string m_activeId = "cursor";
    DrawingDocument m_defaultDrawings;
    DrawingDocument* m_drawings = &m_defaultDrawings;
    bool m_snapEnabled = false;
    bool m_syncEnabled = false;
    bool m_allDrawingsLocked = false;
    bool m_pointerCaptured = false;
    std::unordered_map<std::string, Style> m_styles;
    std::optional<std::size_t> m_selectedIndex;
    std::optional<std::size_t> m_hoverIndex;
    std::optional<std::size_t> m_positionDragIndex;
    ImVec2 m_selectionScreen{};
    bool m_suppressChartInteraction = false;
};

void registerBuiltinTools(ToolManager& manager);

} // namespace vc::tools
