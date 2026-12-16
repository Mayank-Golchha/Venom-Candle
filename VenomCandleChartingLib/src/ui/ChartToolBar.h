#pragma once

#include <string>

namespace vc {

struct ChartLayout;
namespace tools { class ToolManager; }

// Registry-driven drawing toolbar. Child tools are exposed from their parent's arrow menu.
class ChartToolBar {
public:
    void draw(const ChartLayout& layout, tools::ToolManager& manager);

private:
    std::string m_openMenuParent;
    float m_openMenuY = 0.0f;
};

} // namespace vc
