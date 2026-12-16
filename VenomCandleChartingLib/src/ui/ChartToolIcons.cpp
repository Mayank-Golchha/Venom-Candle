#include "ui/ChartToolIcons.h"

#include <string>
#include <unordered_map>
#include <utility>
#include <cmath>

#include <imgui.h>

namespace vc::icons {
namespace {

struct IconEntry { std::string markup; IconPainter painter = nullptr; };
using Registry = std::unordered_map<std::string, IconEntry>;
Registry& registry()
{
    static Registry icons;
    return icons;
}

std::string svg24(std::string_view body)
{
    std::string out = "<svg viewBox=\"0 0 24 24\" width=\"1em\" height=\"1em\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.8\" stroke-linecap=\"round\" stroke-linejoin=\"round\">";
    out.append(body);
    out += "</svg>";
    return out;
}

void add(std::string_view id, std::string_view body)
{
    registry().insert_or_assign(std::string(id), IconEntry{svg24(body), nullptr});
}

} // namespace

bool registerIcon(std::string id, std::string svgMarkup, IconPainter painter)
{
    if (id.empty() || svgMarkup.empty() || painter == nullptr) return false;
    registerChartToolIcons();
    if (registry().contains(id)) return false;
    registry().emplace(std::move(id), IconEntry{std::move(svgMarkup), painter});
    return true;
}

void registerChartToolIcons()
{
    auto& r = registry();
    if (!r.empty()) return;
    add("cursor", "<path d=\"M5 3l6 16 2-6 6-2z\" fill=\"currentColor\" stroke=\"none\"/>");
    add("trend-line", "<path d=\"M4 19 20 5\"/>");
    add("ray", "<path d=\"M4 19 20 5M14 5h6v6\"/>");
    add("extended-line", "<path d=\"M3 20 21 4M3 4v4m0-4h4m14 16v-4m0 4h-4\"/>");
    add("vertical-line", "<path d=\"M12 3v18M8 5h8m-8 14h8\"/>");
    add("horizontal-ray", "<path d=\"M4 12h17m-5-5 5 5-5 5\"/>");
    add("cross-line", "<path d=\"M12 3v18M3 12h18\"/>");
    add("info-line", "<path d=\"M4 19 18 6m-4 0h4v4\"/><circle cx=\"6\" cy=\"18\" r=\"2\"/>");
    add("trend-angle", "<path d=\"M4 19h16M4 19 18 7m-14 5a7 7 0 0 1 7 7\"/>");
    add("horizontal-lines", "<path d=\"M4 7h16M4 12h16M4 17h16\"/>");
    add("wave", "<path d=\"M3 17l4-9 4 6 4-8 6 11\"/>");
    add("long-short", "<rect x=\"4\" y=\"4\" width=\"16\" height=\"16\"/><path d=\"M4 12h16M12 4v16\"/>");
    add("short-position", "<path d=\"M4 5h16v14H4zM4 12h16M8 5v5m8 4v5\"/>");
    add("lock", "<rect x=\"5\" y=\"10\" width=\"14\" height=\"11\" rx=\"2\"/><path d=\"M8 10V7a4 4 0 1 1 8 0v3\"/>");
    add("unlock", "<rect x=\"5\" y=\"10\" width=\"14\" height=\"11\" rx=\"2\"/><path d=\"M8 10V7a4 4 0 0 1 7-2\"/>");
    add("trash", "<path d=\"M4 7h16M10 11v6m4-6v6M6 7l1 14h10l1-14M9 7V4h6v3\"/>");
    add("more", "<circle cx=\"5\" cy=\"12\" r=\"1\"/><circle cx=\"12\" cy=\"12\" r=\"1\"/><circle cx=\"19\" cy=\"12\" r=\"1\"/>");
    add("brush", "<path d=\"m5 18 11-11a2 2 0 0 1 3 3L8 21\"/><path d=\"M5 18c-2 0-3 1-3 3 2 0 4-1 4-3\"/>");
    add("rectangle", "<rect x=\"4\" y=\"5\" width=\"16\" height=\"14\" rx=\"1\"/>");
    add("type", "<path d=\"M5 6V4h14v2M12 4v16M9 20h6\"/>");
    add("flag", "<path d=\"M6 21V3\"/><path d=\"M6 4h12l-3 4 3 4H6\"/>");
    add("ruler", "<path d=\"m4 17 13-13 4 4L8 21z\"/><path d=\"m12 9 2 2m1-5 2 2m-8 5 2 2\"/>");
    add("eraser", "<path d=\"m4 15 9-10a2 2 0 0 1 3 0l4 4a2 2 0 0 1 0 3l-8 8H8z\"/><path d=\"m8 11 8 8m-5 0h11\"/>");
    add("magnet", "<path d=\"M5 13V8a7 7 0 0 1 14 0v5\"/><path d=\"M5 10h4v4H5zm10 0h4v4h-4z\"/><path d=\"M5 14a7 7 0 0 0 14 0\"/>");
    add("pen-lock", "<path d=\"m4 17 11-11a2 2 0 0 1 3 3L7 20l-4 1z\"/><rect x=\"14\" y=\"14\" width=\"8\" height=\"7\" rx=\"1\"/><path d=\"M16 14v-2a2 2 0 0 1 4 0v2\"/>");
    add("pen-sync", "<path d=\"m3 16 11-11a2 2 0 0 1 3 3L7 18l-4 1z\"/><path d=\"M14 18a5 5 0 0 0 8-3m0 0v3m0-3h-3\"/>");
    add("collapse", "<path d=\"m16 6-4 4-4-4m8 8-4-4-4 4\"/>");
    add("gear", "<path d=\"M10 2h4l.5 2.4c.7.2 1.3.6 1.8 1l2.3-.7 2 3.5-1.8 1.5c.1.6.1 1.3 0 1.9l1.8 1.5-2 3.5-2.3-.7c-.5.4-1.1.8-1.8 1L14 20h-4l-.5-2.4c-.7-.2-1.3-.6-1.8-1l-2.3.7-2-3.5 1.8-1.5a6 6 0 0 1 0-1.9L3.4 9l2-3.5 2.3.7c.5-.4 1.1-.8 1.8-1z\"/><circle cx=\"12\" cy=\"11\" r=\"2.5\"/>");
    add("date-price-range", "<rect x=\"4\" y=\"5\" width=\"16\" height=\"14\"/><path d=\"m6 16 5-5 3 2 4-5\"/>");
    add("magnifier", "<circle cx=\"10\" cy=\"10\" r=\"6\"/><path d=\"m14.5 14.5 5 5\"/>");
    add("anchored-vwap", "<path d=\"M4 6v12m0-6h16M7 16l3-5 3 3 4-7\"/>");
    add("volume-profile", "<path d=\"M4 5h11M4 9h16M4 13h8M4 17h13M4 21h7\"/>");
    add("fixed-range-time-profile", "<path d=\"M4 3v18M6 5.5h4v2H6zm0 3.5h8v2H6zm0 3.5h14v2H6zm0 3.5h10v2H6zm0 3.5h5v2H6z\" fill=\"none\"/><path d=\"M6 12.5h14v2H6z\" fill=\"currentColor\" stroke=\"none\"/>");
    add("star", "<path d=\"m12 3 2.8 5.7 6.2.9-4.5 4.4 1.1 6.2-5.6-3-5.6 3 1.1-6.2L3 9.6l6.2-.9z\"/>");
}

std::optional<std::string_view> iconMarkup(std::string_view id)
{
    const auto& r = registry();
    const auto it = r.find(std::string(id));
    if (it == r.end()) return std::nullopt;
    return it->second.markup;
}

void drawIcon(ImDrawList* dl, std::string_view id, float centerX,
              float centerY, float size, unsigned int color)
{
    if (dl == nullptr) return;
    const auto registered = registry().find(std::string(id));
    if (registered == registry().end()) return;
    if (registered->second.painter) {
        registered->second.painter(dl, centerX, centerY, size, color);
        return;
    }
    const float u = size / 24.0f;
    const auto pt = [&](float x, float y) { return ImVec2(centerX + (x - 12.0f) * u, centerY + (y - 12.0f) * u); };
    const auto line = [&](float x1, float y1, float x2, float y2, float w = 1.7f) {
        dl->AddLine(pt(x1, y1), pt(x2, y2), color, w * u);
    };
    if (id == "cursor") {
        const ImVec2 p[] = {pt(6, 3), pt(18, 17), pt(12, 16), pt(10, 22)};
        dl->AddConvexPolyFilled(p, 4, color);
    } else if (id == "trend-line") {
        line(4, 19, 20, 5, 1.9f);
    } else if (id == "ray") {
        line(4, 19, 20, 5, 1.9f); line(14, 5, 20, 5); line(20, 5, 20, 11);
    } else if (id == "extended-line") {
        line(3, 20, 21, 4, 1.8f); line(3, 4, 3, 8); line(3, 4, 7, 4); line(21, 20, 17, 20); line(21, 20, 21, 16);
    } else if (id == "vertical-line") {
        line(12, 3, 12, 21); line(8, 5, 16, 5); line(8, 19, 16, 19);
    } else if (id == "horizontal-ray") {
        line(4, 12, 21, 12); line(16, 7, 21, 12); line(16, 17, 21, 12);
    } else if (id == "cross-line") {
        line(12, 3, 12, 21); line(3, 12, 21, 12);
    } else if (id == "info-line") {
        line(4, 19, 18, 6); line(14, 6, 18, 6); line(18, 6, 18, 10); dl->AddCircle(pt(5, 19), 2.0f * u, color, 0, 1.5f * u);
    } else if (id == "trend-angle") {
        line(4, 19, 20, 19); line(4, 19, 18, 7); line(4, 12, 4, 19);
    } else if (id == "horizontal-lines") {
        line(4, 7, 20, 7); line(4, 12, 20, 12); line(4, 17, 20, 17);
    } else if (id == "wave") {
        const ImVec2 p[] = {pt(3, 18), pt(7, 9), pt(11, 15), pt(15, 7), pt(21, 18)};
        dl->AddPolyline(p, 5, color, ImDrawFlags_None, 1.8f * u);
    } else if (id == "long-short") {
        dl->AddRect(pt(4, 4), pt(20, 20), color, 1.2f * u, 0, 1.7f * u);
        line(4, 12, 20, 12, 1.4f);
        line(8, 8, 8, 11); line(16, 13, 16, 16);
    } else if (id == "short-position") {
        dl->AddRect(pt(4, 4), pt(20, 20), color, 1.2f * u, 0, 1.7f * u);
        line(4, 12, 20, 12, 1.4f);
        line(8, 5, 8, 10); line(6, 8, 8, 10); line(10, 8, 8, 10);
        line(16, 14, 16, 19); line(14, 17, 16, 19); line(18, 17, 16, 19);
    } else if (id == "brush") {
        line(6, 17, 18, 5, 2.2f); dl->AddCircle(pt(5, 19), 2.2f * u, color, 0, 1.5f * u);
    } else if (id == "rectangle") {
        dl->AddRect(pt(4, 5), pt(20, 19), color, 1.0f * u, 0, 1.8f * u);
    } else if (id == "type") {
        line(5, 6, 19, 6); line(12, 6, 12, 19); line(9, 19, 15, 19);
    } else if (id == "flag") {
        line(6, 4, 6, 21);
        const ImVec2 p[] = {pt(7, 5), pt(19, 5), pt(16, 9), pt(19, 13), pt(7, 13)};
        dl->AddPolyline(p, 5, color, ImDrawFlags_Closed, 1.8f * u);
    } else if (id == "ruler") {
        const ImVec2 ruler[] = {pt(4, 17), pt(16, 5), pt(20, 9), pt(8, 21)};
        dl->AddPolyline(ruler, 4, color, ImDrawFlags_Closed, 1.7f * u);
        line(9, 13, 11, 15, 1.4f); line(12, 10, 14, 12, 1.4f); line(15, 7, 17, 9, 1.4f);
    } else if (id == "eraser") {
        const ImVec2 p[] = {pt(4, 15), pt(13, 5), pt(19, 10), pt(11, 19), pt(7, 19)};
        dl->AddPolyline(p, 5, color, ImDrawFlags_Closed, 1.8f * u); line(11, 19, 21, 19);
    } else if (id == "magnet") {
        dl->PathClear();
        dl->PathLineTo(pt(5, 5));
        dl->PathLineTo(pt(5, 13));
        dl->PathBezierCubicCurveTo(pt(5, 21), pt(19, 21), pt(19, 13), 16);
        dl->PathLineTo(pt(19, 5));
        dl->PathStroke(color, ImDrawFlags_None, 2.2f * u);
        dl->AddRectFilled(pt(3.5f, 4), pt(7.5f, 9), IM_COL32(76, 164, 255, 255), 0.8f * u);
        dl->AddRectFilled(pt(16.5f, 4), pt(20.5f, 9), IM_COL32(242, 103, 111, 255), 0.8f * u);
        line(5.5f, 10, 8.5f, 10, 1.2f);
        line(15.5f, 10, 18.5f, 10, 1.2f);
    } else if (id == "pen-lock" || id == "pen-sync") {
        const ImVec2 pen[] = {pt(4, 18), pt(14, 8), pt(17, 11), pt(7, 21), pt(3, 22)};
        dl->AddConvexPolyFilled(pen, 5, color);
        line(4, 21, 7, 20, 1.2f);
        if (id == "pen-lock") {
            dl->AddRectFilled(pt(14, 14), pt(21, 21), IM_COL32(25, 28, 34, 255), 1.0f * u);
            dl->AddRect(pt(14, 14), pt(21, 21), IM_COL32(110, 190, 255, 255), 1.0f * u, 0, 1.3f * u);
            dl->PathClear();
            dl->PathLineTo(pt(16, 14));
            dl->PathLineTo(pt(16, 12.5f));
            dl->PathBezierCubicCurveTo(pt(16, 10.5f), pt(19, 10.5f), pt(19, 12.5f), 5);
            dl->PathLineTo(pt(19, 14));
            dl->PathStroke(IM_COL32(185, 218, 248, 255), ImDrawFlags_None, 1.3f * u);
        } else {
            const ImU32 syncBlue = IM_COL32(105, 185, 255, 255);
            dl->PathArcTo(pt(17, 17), 4.2f * u, 3.5f, 5.75f, 12);
            dl->PathStroke(syncBlue, ImDrawFlags_None, 1.5f * u);
            line(18.5f, 12.8f, 21, 13, 1.5f);
            line(18.5f, 12.8f, 19.2f, 15, 1.5f);
            dl->PathArcTo(pt(17, 17), 4.2f * u, 0.35f, 2.6f, 12);
            dl->PathStroke(syncBlue, ImDrawFlags_None, 1.5f * u);
            line(15.4f, 21, 13.2f, 20, 1.5f);
            line(15.4f, 21, 14.6f, 18.8f, 1.5f);
        }
    } else if (id == "lock" || id == "unlock") {
        dl->AddRect(pt(5, 10), pt(19, 21), color, 2.0f * u, 0, 1.7f * u);
        if (id == "lock") {
            dl->PathArcTo(pt(12, 9), 4.0f * u, 3.14159f, 6.28318f, 12);
            dl->PathStroke(color, ImDrawFlags_None, 1.8f * u);
        } else {
            dl->PathArcTo(pt(11, 9), 4.0f * u, 3.14159f, 5.3f, 12);
            dl->PathStroke(color, ImDrawFlags_None, 1.8f * u);
        }
    } else if (id == "trash") {
        line(5, 7, 19, 7); line(9, 7, 9, 4); line(9, 4, 15, 4); line(15, 4, 15, 7);
        line(7, 8, 8, 20); line(17, 8, 16, 20); line(8, 20, 16, 20);
        line(10, 10, 10, 17); line(14, 10, 14, 17);
    } else if (id == "more") {
        dl->AddCircleFilled(pt(5, 12), 1.4f * u, color);
        dl->AddCircleFilled(pt(12, 12), 1.4f * u, color);
        dl->AddCircleFilled(pt(19, 12), 1.4f * u, color);
    } else if (id == "gear") {
        dl->AddCircle(pt(12, 12), 7.4f * u, color, 12, 1.8f * u);
        dl->AddCircle(pt(12, 12), 2.7f * u, color, 10, 1.6f * u);
        for (int i = 0; i < 8; ++i) {
            const float a = 0.785398163f * i;
            const float x1 = 12.0f + 7.0f * std::cos(a), y1 = 12.0f + 7.0f * std::sin(a);
            const float x2 = 12.0f + 9.5f * std::cos(a), y2 = 12.0f + 9.5f * std::sin(a);
            line(x1, y1, x2, y2, 1.8f);
        }
    } else if (id == "date-price-range") {
        dl->AddRect(pt(4, 5), pt(20, 19), color, 0.0f, 0, 1.6f * u); line(6, 16, 18, 8);
    } else if (id == "magnifier") {
        dl->AddCircle(pt(10, 10), 6.0f * u, color, 16, 1.8f * u); line(14, 14, 20, 20, 1.8f);
    } else if (id == "anchored-vwap") {
        line(4, 5, 4, 19); line(4, 12, 20, 12); line(7, 17, 10, 9); line(10, 9, 14, 15); line(14, 15, 18, 7);
    } else if (id == "volume-profile") {
        line(5, 5, 15, 5); line(5, 9, 20, 9); line(5, 13, 12, 13); line(5, 17, 18, 17); line(5, 21, 10, 21);
    } else if (id == "fixed-range-time-profile") {
        line(4, 3, 4, 21, 1.75f);
        const auto bar = [&](float x, float y, float w, bool poc = false) {
            const ImVec2 a = pt(x, y), b = pt(x + w, y + 2.0f);
            if (poc) dl->AddRectFilled(a, b, color, 0.5f * u);
            else dl->AddRect(a, b, color, 0.5f * u, 0, 1.5f * u);
        };
        bar(6, 4.5f, 4); bar(6, 8, 8); bar(6, 11.5f, 14, true);
        bar(6, 15, 10); bar(6, 18.5f, 5);
    } else if (id == "star") {
        const ImVec2 p[] = {pt(12, 3), pt(14.8f, 8.7f), pt(21, 9.6f), pt(16.5f, 14), pt(17.6f, 20.2f), pt(12, 17.2f), pt(6.4f, 20.2f), pt(7.5f, 14), pt(3, 9.6f), pt(9.2f, 8.7f)};
        dl->AddPolyline(p, 10, color, ImDrawFlags_Closed, 1.5f * u);
    } else if (id == "collapse") {
        line(16, 6, 12, 10); line(12, 10, 8, 6); line(16, 14, 12, 10); line(12, 10, 8, 14);
    }
}

} // namespace vc::icons
