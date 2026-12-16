#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "utils/Rect.h"

namespace vc {

enum class ChartPanelType { Price, Options };
enum class LayoutPreset { OnePanel, TwoHorizontal, TwoVertical, ThreeLeft, ThreeTop, FourPanelGrid, FiveLeftTall, FiveRightTall };

// Owns panel identity/type and computes panel rectangles. It deliberately does
// not own charts or renderers; ChartManager can bind each panel's chartId later.
class LayoutManager {
public:
    struct VerticalSplitter {
        int id = -1;
        double x = 0.0;
        double top = 0.0;
        double bottom = 0.0;
    };
    struct HorizontalSplitter {
        int id = -1;
        double y = 0.0;
        double left = 0.0;
        double right = 0.0;
    };

    struct Panel {
        std::string id;
        std::string chartId;
        ChartPanelType type = ChartPanelType::Price;
        Rect bounds;
        bool visible = false;
    };

    // Adds an independently identified panel. chartId identifies the stateful
    // price Chart or options graph instance managed elsewhere.
    Panel& addPanel(std::string id, std::string chartId, ChartPanelType type);
    bool removePanel(std::string_view id);
    bool setPanelType(std::string_view id, ChartPanelType type);

    // Applying a larger preset creates default price panels as needed. Smaller
    // presets hide extra panels without deleting them or their associated state.
    void setPreset(LayoutPreset preset);
    [[nodiscard]] LayoutPreset preset() const noexcept { return m_preset; }
    [[nodiscard]] std::size_t visiblePanelCount() const noexcept { return m_visibleCount; }

    // Assigns rectangles to visible panels within the supplied content area.
    void arrange(const Rect& content);
    [[nodiscard]] std::vector<VerticalSplitter> verticalSplitters(const Rect& content) const;
    [[nodiscard]] int hoveredVerticalSplitter(double x, double y, const Rect& content) const;
    bool handleVerticalSplitter(double x, double y, bool pressed, bool held, bool released,
                                const Rect& content);
    [[nodiscard]] std::vector<HorizontalSplitter> horizontalSplitters(const Rect& content) const;
    [[nodiscard]] int hoveredHorizontalSplitter(double x, double y, const Rect& content) const;
    bool handleHorizontalSplitter(double x, double y, bool pressed, bool held, bool released,
                                  const Rect& content);
    [[nodiscard]] bool draggingVerticalSplitter() const noexcept { return m_dragSplitterId >= 0; }
    [[nodiscard]] int activeVerticalSplitterId() const noexcept { return m_dragSplitterId; }
    [[nodiscard]] bool draggingHorizontalSplitter() const noexcept { return m_dragHorizontalSplitterId >= 0; }
    [[nodiscard]] int activeHorizontalSplitterId() const noexcept { return m_dragHorizontalSplitterId; }
    [[nodiscard]] const std::vector<Panel>& panels() const noexcept { return m_panels; }
    [[nodiscard]] const Panel* panelAt(double x, double y) const noexcept;
    [[nodiscard]] Panel* find(std::string_view id) noexcept;
    [[nodiscard]] const Panel* find(std::string_view id) const noexcept;

private:
    [[nodiscard]] static std::size_t slotCount(LayoutPreset preset) noexcept;
    void ensureSlots(std::size_t count);
    std::vector<Panel> m_panels;
    LayoutPreset m_preset = LayoutPreset::OnePanel;
    std::size_t m_visibleCount = 1;
    std::size_t m_nextDefaultId = 1;
    double m_columnSplit = 0.5;
    double m_lowerRowSplit = 0.5;
    double m_twoRowSplit = 0.5;
    double m_threeLeftRowSplit = 0.5;
    double m_fourRowSplits[2] = {0.5, 0.5};
    double m_fiveRowSplits[2] = {0.5, 0.5};
    double m_fiveColumnSplits[2] = {1.0 / 3.0, 2.0 / 3.0};
    int m_dragSplitterId = -1;
    int m_dragHorizontalSplitterId = -1;
};

} // namespace vc
