#pragma once

#include "charts/Chart.h"
#include "charts/ChartLayout.h"

struct ImDrawList;

namespace vc {

// Lightweight ImGui renderer for timestamped option Greeks supplied to a Chart.
class OptionsGraphRenderer {
public:
    void draw(ImDrawList* drawList, const Chart& chart, const ChartLayout& layout) const;
};

} // namespace vc
