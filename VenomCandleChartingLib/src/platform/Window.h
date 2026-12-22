#pragma once

#include <filesystem>
#include <string_view>

#include "core/Config.h"

struct SDL_Window;

namespace vc {

void setSdlWindowIcon(SDL_Window* window, const std::filesystem::path& path);

// RAII wrapper around the SDL3 window. Vulkan surface creation is handled by
// VulkanContext, which keeps platform and graphics responsibilities separate.
class Window {
public:
    explicit Window(const WindowConfig& config);
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&) = delete;
    Window& operator=(Window&&) = delete;

    [[nodiscard]] SDL_Window* handle() const noexcept { return m_window; }
    void pixelSize(int& width, int& height) const;
    [[nodiscard]] bool minimized() const;

    void setTitle(std::string_view title);
    void setIcon(const std::filesystem::path& path);
    void show();

private:
    SDL_Window* m_window = nullptr;
    bool m_startMaximized = false;
};

} // namespace vc
