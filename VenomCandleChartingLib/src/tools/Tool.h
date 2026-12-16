#pragma once

#include <functional>
#include <memory>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>

#include "charts/Chart.h"
#include "charts/ChartLayout.h"

namespace vc::tools {

enum class ToolRole { Selection, Drawing, ToggleSnap, ToggleLock, ToggleSync };

// parentId places an item in a dropdown opened by another tool. section is an
// optional heading within that submenu (for example MEASUREMENTS or VOLUME).
struct ToolDescriptor {
    std::string id;
    std::string label;
    std::string iconId;
    std::string parentId;
    std::string section;
    ToolRole role = ToolRole::Drawing;
    // Keep tools such as the eraser active after each pointer action.
    bool sticky = false;
    // For one-shot actions (for example Magnifier) that don't add a Drawing.
    bool completeOnClick = false;
};

struct ToolPoint { double index = 0.0; double price = 0.0; };
struct ToolPointer { ImVec2 screen{}; ToolPoint chart{}; bool insidePlot = false; };

class Drawing {
public:
    explicit Drawing(Color initialColor = {0.72f, 0.79f, 0.9f, 1.0f}) : color(initialColor) {}
    virtual ~Drawing() = default;
    virtual void draw(ImDrawList* drawList, const Chart& chart,
                      const ChartLayout& layout) const = 0;
    [[nodiscard]] virtual double hitDistance(ImVec2 screen,
                                             const Chart& chart) const = 0;
    virtual void setStyle(Color nextColor, float nextWidth) noexcept
    { color = nextColor; width = nextWidth; }
    [[nodiscard]] Color styleColor() const noexcept { return color; }
    [[nodiscard]] float styleWidth() const noexcept { return width; }
    [[nodiscard]] const std::string& id() const noexcept { return m_id; }
    [[nodiscard]] const std::string& kind() const noexcept { return m_kind; }
    void setIdentity(std::string id, std::string kind)
    { m_id = std::move(id); m_kind = std::move(kind); }
    bool locked = false;
protected:
    Color color{0.72f, 0.79f, 0.9f, 1.0f};
    float width = 2.0f;
private:
    std::string m_id;
    std::string m_kind = "unknown";
};

class DrawingDocument {
public:
    Drawing* add(std::unique_ptr<Drawing> drawing, std::string kind = {});
    void setCreationStyle(Color color, float width) noexcept { m_creationColor = color; m_creationWidth = width; }
    void eraseNearest(ImVec2 screen, const Chart& chart, double maxDistance = 14.0);
    void erase(std::size_t index);
    bool eraseById(std::string_view id);
    [[nodiscard]] Drawing* findById(std::string_view id) noexcept;
    [[nodiscard]] const Drawing* findById(std::string_view id) const noexcept;
    void setLocked(bool locked) noexcept;
    [[nodiscard]] std::size_t nearestIndex(ImVec2 screen, const Chart& chart, double maxDistance = 14.0) const;
    [[nodiscard]] Drawing* at(std::size_t index) noexcept;
    [[nodiscard]] const Drawing* at(std::size_t index) const noexcept;
    void draw(ImDrawList* drawList, const Chart& chart, const ChartLayout& layout) const;
    [[nodiscard]] std::size_t size() const noexcept { return m_drawings.size(); }

private:
    std::vector<std::unique_ptr<Drawing>> m_drawings;
    std::uint64_t m_nextDrawingId = 1;
    bool m_locked = false;
    Color m_creationColor{0.72f, 0.79f, 0.9f, 1.0f};
    float m_creationWidth = 2.0f;
};

class ToolManager;
struct ToolContext {
    Chart& chart;
    ToolManager& manager;
    DrawingDocument& drawings;
};

class ChartTool {
public:
    virtual ~ChartTool() = default;
    virtual void pointerDown(ToolContext&, const ToolPointer&) {}
    virtual void pointerMove(ToolContext&, const ToolPointer&) {}
    virtual void pointerUp(ToolContext&, const ToolPointer&) {}
    virtual void doubleClick(ToolContext&, const ToolPointer&) {}
    virtual void cancel() {}
    virtual void drawPreview(ImDrawList*, const Chart&, const ChartLayout&) const {}
};

using ToolFactory = std::function<std::unique_ptr<ChartTool>()>;

} // namespace vc::tools
