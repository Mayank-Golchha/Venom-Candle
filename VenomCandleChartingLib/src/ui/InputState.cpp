#include "ui/InputState.h"

#include <imgui.h>

namespace vc {

InputState InputState::capture()
{
    const ImGuiIO& io = ImGui::GetIO();

    InputState state;
    state.mouseX = io.MousePos.x;
    state.mouseY = io.MousePos.y;
    for (int button = 0; button < 3; ++button) {
        state.mouseDown[button] = ImGui::IsMouseDown(button);
        state.mouseClicked[button] = ImGui::IsMouseClicked(button);
        state.mouseReleased[button] = ImGui::IsMouseReleased(button);
    }
    state.doubleClicked = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    state.wheel = io.MouseWheel;
    state.wheelHorizontal = io.MouseWheelH;
    state.shift = io.KeyShift;
    state.ctrl = io.KeyCtrl;
    state.alt = io.KeyAlt;
    state.wantsMouse = io.WantCaptureMouse;
    state.resetView = ImGui::IsKeyPressed(ImGuiKey_R, false) || ImGui::IsKeyPressed(ImGuiKey_Home, false);
    return state;
}

} // namespace vc
