#pragma once

namespace vc {

// Frame-snapshot of the input state used by chart interaction. Coordinates are
// in framebuffer pixels.
struct InputState {
    double mouseX = 0.0;
    double mouseY = 0.0;
    bool mouseDown[3] = {false, false, false};
    bool mouseClicked[3] = {false, false, false};
    bool mouseReleased[3] = {false, false, false};
    bool doubleClicked = false;
    double wheel = 0.0;
    double wheelHorizontal = 0.0;
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
    bool wantsMouse = false;
    bool resetView = false;

    static InputState capture();
};

} // namespace vc
