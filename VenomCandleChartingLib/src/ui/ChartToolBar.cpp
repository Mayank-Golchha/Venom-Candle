#include "ui/ChartToolBar.h"

#include <algorithm>
#include <string>
#include <vector>

#include <imgui.h>

#include "charts/ChartLayout.h"
#include "tools/ToolManager.h"
#include "tools/DrawingPrimitives.h"
#include "ui/ChartToolIcons.h"

namespace vc {
namespace {
void drawButton(ImDrawList* dl, const tools::ToolDescriptor& tool, tools::ToolManager& manager,
                ImVec2 origin, float barW, float y, std::size_t index,
                std::string& openMenuParent, float& submenuAnchorY, bool& submenuButtonHovered,
                bool& submenuButtonClicked)
{
    const bool hasChildren = !manager.childrenOf(tool.id).empty();
    const float buttonW = hasChildren ? 24.0f : 32.0f;
    const float x = origin.x + (barW - buttonW) * 0.5f;
    ImGui::SetCursorScreenPos({x, origin.y + y});
    ImGui::PushID(static_cast<int>(index));
    const bool clicked = ImGui::InvisibleButton("##tool", {buttonW, buttonW});
    const bool hovered = ImGui::IsItemHovered();
    const bool selected = manager.activeId() == tool.id;
    if (hovered || selected) dl->AddRectFilled({x, origin.y + y}, {x + buttonW, origin.y + y + buttonW},
        selected ? IM_COL32(51, 53, 58, 255) : IM_COL32(40, 42, 46, 255), 6.0f);
    if (tool.role == tools::ToolRole::ToggleSnap && manager.snapEnabled())
        dl->AddRectFilled({x, origin.y + y}, {x + buttonW, origin.y + y + buttonW}, IM_COL32(51, 53, 58, 255), 6.0f);
    if (tool.role == tools::ToolRole::ToggleLock && manager.drawingsLocked())
        dl->AddRectFilled({x, origin.y + y}, {x + buttonW, origin.y + y + buttonW}, IM_COL32(51, 53, 58, 255), 6.0f);
    icons::drawIcon(dl, tool.iconId, x + buttonW * 0.5f, origin.y + y + buttonW * 0.5f,
                    hasChildren ? 19.0f : 22.0f, IM_COL32(183, 186, 194, 255));
    if (hovered) ImGui::SetTooltip("%s", tool.label.c_str());
    if (clicked) manager.activate(tool.id);
    ImGui::PopID();

    if (hasChildren) {
        const float arrowX = origin.x + barW - 14.0f;
        const float arrowY = origin.y + y + 4.0f;
        ImGui::SetCursorScreenPos({arrowX - 2.0f, arrowY});
        ImGui::PushID(static_cast<int>(index));
        const bool arrowClicked = ImGui::InvisibleButton("##submenu", {14.0f, 18.0f});
        const bool arrowHovered = ImGui::IsItemHovered();
        ImGui::PopID();
        submenuButtonHovered |= arrowHovered;
        if (arrowClicked) {
            openMenuParent = tool.id;
            submenuAnchorY = origin.y + y + 2.0f;
            submenuButtonClicked = true;
        }
        if (arrowHovered) {
            const float cx = arrowX + 4.0f;
            const float cy = origin.y + y + 15.0f;
            dl->AddLine({cx - 2.0f, cy - 3.0f}, {cx + 1.0f, cy},
                        IM_COL32(220, 224, 232, 255), 1.6f);
            dl->AddLine({cx + 1.0f, cy}, {cx - 2.0f, cy + 3.0f},
                        IM_COL32(220, 224, 232, 255), 1.6f);
        }
    }
}
}

void ChartToolBar::draw(const ChartLayout& layout, tools::ToolManager& manager)
{
    icons::registerChartToolIcons();
    const ImVec2 pos{static_cast<float>(layout.toolBar.x), static_cast<float>(layout.toolBar.y)};
    const ImVec2 size{static_cast<float>(layout.toolBar.w), static_cast<float>(layout.toolBar.h)};
    if (size.x <= 0.0f || size.y <= 0.0f) return;
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, {0, 0, 0, 0});
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin("##chart_tool_bar", nullptr, flags)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetWindowPos();
        const float barW = size.x;
        dl->AddRectFilled(origin, {origin.x + barW, origin.y + size.y}, IM_COL32(19, 20, 23, 255));
        dl->AddLine({origin.x + barW - 1.0f, origin.y}, {origin.x + barW - 1.0f, origin.y + size.y}, IM_COL32(47, 49, 53, 255));

        std::vector<const tools::ToolDescriptor*> roots;
        for (const auto& descriptor : manager.descriptors()) if (descriptor.parentId.empty()) roots.push_back(&descriptor);
        const auto drawSeparator = [&](float y) { dl->AddLine({origin.x + 6, origin.y + y}, {origin.x + barW - 6, origin.y + y}, IM_COL32(48, 50, 54, 255)); };
        constexpr float rowH = 36.0f, startY = 6.0f;
        bool submenuButtonHovered = false;
        bool submenuButtonClicked = false;
        const std::size_t topCount = std::min<std::size_t>(5, roots.size());
        for (std::size_t i = 0; i < topCount; ++i) {
            const auto& tool = *roots[i];
            const float y = startY + rowH * static_cast<float>(i);
            drawButton(dl, tool, manager, origin, barW, y, i, m_openMenuParent, m_openMenuY,
                       submenuButtonHovered, submenuButtonClicked);
        }
        const float separator1 = startY + rowH * static_cast<float>(topCount) + 2.0f;
        drawSeparator(separator1);
        const float secondStart = separator1 + 9.0f;
        const std::size_t secondEnd = std::min(roots.size(), topCount + 3);
        for (std::size_t i = topCount; i < secondEnd; ++i)
            drawButton(dl, *roots[i], manager, origin, barW,
                       secondStart + rowH * static_cast<float>(i - topCount), i,
                       m_openMenuParent, m_openMenuY, submenuButtonHovered, submenuButtonClicked);
        const float separator2 = secondStart + rowH * static_cast<float>(secondEnd - topCount) + 2.0f;
        drawSeparator(separator2);
        const float thirdStart = separator2 + 9.0f;
        for (std::size_t i = secondEnd; i < roots.size(); ++i)
            drawButton(dl, *roots[i], manager, origin, barW,
                       thirdStart + rowH * static_cast<float>(i - secondEnd), i,
                       m_openMenuParent, m_openMenuY, submenuButtonHovered, submenuButtonClicked);

        const float collapseY = std::max(4.0f, size.y - 36.0f);
        const float collapseX = origin.x + (barW - 32.0f) * 0.5f;
        ImGui::SetCursorScreenPos({collapseX, origin.y + collapseY});
        ImGui::InvisibleButton("##collapse_tool_bar", {32.0f, 32.0f});
        icons::drawIcon(dl, "collapse", collapseX + 16.0f, origin.y + collapseY + 16.0f,
                        20.0f, IM_COL32(145, 148, 156, 255));

        if (!m_openMenuParent.empty()) {
            const auto children = manager.childrenOf(m_openMenuParent);
            const float menuW = 330.0f;
            float menuH = 16.0f;
            std::string previousSection;
            for (const auto* item : children) {
                if (item->section != previousSection) { menuH += 26.0f; previousSection = item->section; }
                menuH += 34.0f;
            }
            menuH += 16.0f;
            const ImVec2 display = ImGui::GetIO().DisplaySize;
            const float menuY = std::clamp(m_openMenuY, 8.0f,
                std::max(8.0f, display.y - menuH - 8.0f));
            const ImVec2 menuPos{origin.x + barW - 1.0f, menuY};
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const bool overMenu = mouse.x >= menuPos.x && mouse.x <= menuPos.x + menuW && mouse.y >= menuPos.y && mouse.y <= menuPos.y + menuH;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !overMenu &&
                !submenuButtonHovered && !submenuButtonClicked) m_openMenuParent.clear();
            if (!m_openMenuParent.empty()) {
                ImGui::SetNextWindowPos(menuPos, ImGuiCond_Always);
                ImGui::SetNextWindowSize({menuW, menuH}, ImGuiCond_Always);
                ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(24, 25, 28, 255));
                ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(47, 49, 53, 255));
                ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(54, 56, 61, 255));
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(63, 65, 70, 255));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8, 8});
                const ImGuiWindowFlags menuFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;
                ImGui::Begin("##chart_tool_submenu", nullptr, menuFlags);
                previousSection.clear();
                std::size_t itemIndex = 0;
                for (const auto* item : children) {
                    if (item->section != previousSection) {
                        if (!previousSection.empty()) ImGui::Spacing();
                        ImGui::TextDisabled("%s", item->section.c_str());
                        previousSection = item->section;
                    }
                    ImGui::PushID(static_cast<int>(itemIndex++));
                    ImGui::Selectable("##submenu_item", manager.activeId() == item->id, ImGuiSelectableFlags_None, {0, 34});
                    const bool clicked = ImGui::IsItemClicked();
                    const ImVec2 itemMin = ImGui::GetItemRectMin(), itemMax = ImGui::GetItemRectMax();
                    icons::drawIcon(ImGui::GetWindowDrawList(), item->iconId, itemMin.x + 20, (itemMin.y + itemMax.y) * 0.5f, 17, IM_COL32(180, 183, 190, 255));
                    ImGui::GetWindowDrawList()->AddText({itemMin.x + 42, itemMin.y + 8}, IM_COL32(205, 207, 213, 255), item->label.c_str());
                    ImGui::PopID();
                    if (clicked) { manager.activate(item->id); m_openMenuParent.clear(); }
                }
                ImGui::End();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(4);
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    tools::Drawing* selected = manager.selectedDrawing();
    if (selected || manager.activeId() != "cursor") {
        const ImVec2 anchor = selected ? manager.selectionScreen() : ImVec2{static_cast<float>(layout.plot.x + 180.0), static_cast<float>(layout.plot.y + 8.0)};
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float barX = std::clamp(anchor.x + 12.0f, 8.0f, std::max(8.0f, display.x - 340.0f));
        const float barY = std::clamp(anchor.y - 52.0f, 8.0f, std::max(8.0f, display.y - 48.0f));
        ImGui::SetNextWindowPos({barX, barY}, ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.98f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {7, 5});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {4, 4});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 9.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(31, 32, 36, 250));
        ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(63, 65, 71, 255));
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(42, 43, 48, 255));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(59, 61, 67, 255));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(70, 72, 79, 255));
        if (ImGui::Begin("##drawing_style_toolbar", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
            const auto currentStyle = selected
                ? tools::ToolManager::Style{selected->styleColor(), selected->styleWidth()}
                : manager.activeStyle();
            const auto applyColor = [&](const ImVec4& value) {
                const Color color{value.x, value.y, value.z, value.w};
                if (selected) selected->setStyle(color, selected->styleWidth());
                else manager.setActiveColor(color);
            };
            const ImVec4 activeColor{currentStyle.color.r, currentStyle.color.g, currentStyle.color.b, 1.0f};
            if (ImGui::ColorButton("##current_color", activeColor, ImGuiColorEditFlags_NoTooltip, {25, 25}))
                ImGui::OpenPopup("##drawing_color_palette");
            if (ImGui::BeginPopup("##drawing_color_palette")) {
                static constexpr float hues[] = {0.00f, 0.08f, 0.16f, 0.33f, 0.45f, 0.52f, 0.62f, 0.74f, 0.84f, 0.94f};
                static constexpr float saturation[] = {0.22f, 0.42f, 0.62f, 0.82f, 0.96f, 0.96f, 0.96f};
                static constexpr float value[] = {1.00f, 1.00f, 1.00f, 1.00f, 0.88f, 0.70f, 0.52f};
                for (int gray = 0; gray < 10; ++gray) {
                    const float shade = 0.98f - 0.10f * gray;
                    const ImVec4 c{shade, shade, shade, 1.0f};
                    ImGui::PushID(gray);
                    if (ImGui::ColorButton("##swatch", c, ImGuiColorEditFlags_NoTooltip, {20, 20})) applyColor(c);
                    ImGui::PopID();
                    if (gray < 9) ImGui::SameLine();
                }
                for (int row = 0; row < 7; ++row) {
                    for (int col = 0; col < 10; ++col) {
                        float red, green, blue;
                        ImGui::ColorConvertHSVtoRGB(hues[col], saturation[row], value[row], red, green, blue);
                        const ImVec4 c{red, green, blue, 1.0f};
                        ImGui::PushID(10 + row * 10 + col);
                        if (ImGui::ColorButton("##swatch", c, ImGuiColorEditFlags_NoTooltip, {20, 20})) applyColor(c);
                        ImGui::PopID();
                        if (col < 9) ImGui::SameLine();
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::SameLine(0.0f, 7.0f);
            const ImVec2 widthPos = ImGui::GetCursorScreenPos();
            const bool widthClicked = ImGui::InvisibleButton("##width", {58, 26});
            if (ImGui::IsItemHovered())
                ImGui::GetWindowDrawList()->AddRectFilled(widthPos, {widthPos.x + 58, widthPos.y + 26}, IM_COL32(52, 54, 60, 255), 5.0f);
            ImGui::GetWindowDrawList()->AddLine({widthPos.x + 6, widthPos.y + 13}, {widthPos.x + 21, widthPos.y + 13},
                IM_COL32(215, 217, 222, 255), std::max(1.0f, currentStyle.width));
            const std::string widthLabel = std::to_string(static_cast<int>(currentStyle.width)) + " px";
            ImGui::GetWindowDrawList()->AddText({widthPos.x + 26, widthPos.y + 6}, IM_COL32(220, 222, 228, 255), widthLabel.c_str());
            if (widthClicked) ImGui::OpenPopup("##drawing_width");
            if (ImGui::BeginPopup("##drawing_width")) {
                for (float width : {1.0f, 2.0f, 3.0f, 4.0f}) {
                    const std::string label = std::to_string(static_cast<int>(width)) + " px";
                    if (ImGui::MenuItem(label.c_str(), nullptr, currentStyle.width == width)) {
                        if (selected) selected->setStyle(selected->styleColor(), width);
                        else manager.setActiveWidth(width);
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            ImGui::PushID("drawing_settings_button");
            const ImVec2 gearPos = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##gear", {22.0f, 22.0f});
            if (ImGui::IsItemClicked()) ImGui::OpenPopup("##drawing_settings");
            icons::drawIcon(ImGui::GetWindowDrawList(), "gear", gearPos.x + 11.0f, gearPos.y + 11.0f, 17.0f, IM_COL32(190, 192, 199, 255));
            if (ImGui::BeginPopup("##drawing_settings")) {
                ImGui::TextDisabled("DRAWING SETTINGS");
                auto currentStyle = selected
                    ? tools::ToolManager::Style{selected->styleColor(), selected->styleWidth()}
                    : manager.activeStyle();
                float rgb[3]{currentStyle.color.r, currentStyle.color.g, currentStyle.color.b};
                if (ImGui::ColorEdit3("Color", rgb, ImGuiColorEditFlags_NoInputs)) {
                    if (selected) selected->setStyle({rgb[0], rgb[1], rgb[2], 1.0f}, selected->styleWidth());
                    else manager.setActiveColor({rgb[0], rgb[1], rgb[2], 1.0f});
                }
                float lineWidth = currentStyle.width;
                if (ImGui::SliderFloat("Width", &lineWidth, 0.5f, 6.0f, "%.1f px")) {
                    if (selected) selected->setStyle(selected->styleColor(), lineWidth);
                    else manager.setActiveWidth(lineWidth);
                }
                if (auto* fibonacci = dynamic_cast<tools::FibonacciDrawing*>(selected)) {
                    ImGui::Separator();
                    for (std::size_t i = 0; i < fibonacci->levelCount(); ++i) {
                        bool enabled = fibonacci->levelEnabled(i);
                        ImGui::PushID(static_cast<int>(i));
                        if (ImGui::Checkbox("##enabled", &enabled)) fibonacci->setLevelEnabled(i, enabled);
                        ImGui::SameLine();
                        ImGui::Text("%.1f%%", fibonacci->level(i) * 100.0f);
                        ImGui::SameLine();
                        Color current = fibonacci->levelColor(i);
                        float levelRgb[3]{current.r, current.g, current.b};
                        if (ImGui::ColorEdit3("##level_color", levelRgb, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel))
                            fibonacci->setLevelColor(i, {levelRgb[0], levelRgb[1], levelRgb[2], 1.0f});
                        ImGui::PopID();
                    }
                }
                if (auto* profile = dynamic_cast<tools::VolumeProfileDrawing*>(selected)) {
                    ImGui::Separator();
                    ImGui::TextDisabled("VOLUME PROFILE");
                    int barHeight = profile->barHeight();
                    if (ImGui::SliderInt("Bar height", &barHeight, 1, 16))
                        profile->setBarHeight(barHeight);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Smaller bars create more price rows.");
                    const auto colorControl = [](const char* label, Color value, auto setter) {
                        float rgb[3]{value.r, value.g, value.b};
                        if (ImGui::ColorEdit3(label, rgb, ImGuiColorEditFlags_NoInputs))
                            (void)(setter(Color{rgb[0], rgb[1], rgb[2], 1.0f}));
                    };
                    colorControl("Total volume", profile->totalVolumeColor(), [profile](Color c) { profile->setTotalVolumeColor(c); });
                    colorControl("Positive delta", profile->positiveDeltaColor(), [profile](Color c) { profile->setPositiveDeltaColor(c); });
                    colorControl("Negative delta", profile->negativeDeltaColor(), [profile](Color c) { profile->setNegativeDeltaColor(c); });
                    colorControl("POC", profile->pocColor(), [profile](Color c) { profile->setPocColor(c); });
                    colorControl("VAH / VAL", profile->valueAreaColor(), [profile](Color c) { profile->setValueAreaColor(c); });
                    ImGui::Checkbox("Show volume bars", &profile->showVolume);
                    ImGui::Checkbox("Delta", &profile->showDelta);
                    ImGui::Checkbox("Show POC", &profile->showPoc);
                    ImGui::Checkbox("Show VAH", &profile->showVah);
                    ImGui::Checkbox("Show VAL", &profile->showVal);
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
            const auto iconButton = [&](const char* id, const char* icon, bool active = false) {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const bool clicked = ImGui::InvisibleButton(id, {26, 26});
                if (active || ImGui::IsItemHovered())
                    ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + 26, p.y + 26},
                        active ? IM_COL32(67, 69, 76, 255) : IM_COL32(52, 54, 60, 255), 6.0f);
                icons::drawIcon(ImGui::GetWindowDrawList(), icon, p.x + 13, p.y + 13, 17,
                                IM_COL32(210, 212, 218, 255));
                return clicked;
            };
            if (selected) {
                ImGui::SameLine(0.0f, 1.0f);
                if (iconButton("##lock", selected->locked ? "lock" : "unlock", selected->locked))
                    selected->locked = !selected->locked;
                ImGui::SameLine(0.0f, 1.0f);
                if (iconButton("##delete", "trash")) { manager.deleteSelected(); selected = nullptr; }
            }
        }
        ImGui::End();
        ImGui::PopStyleColor(5);
        ImGui::PopStyleVar(5);
    }
}

} // namespace vc
