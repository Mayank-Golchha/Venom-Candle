#include "platform/Window.h"

#include <SDL3/SDL.h>
#include <png.h>

#include <vector>
#include <stdexcept>
#include <string>
#include <mutex>
#include <cstddef>

namespace vc {
namespace {
std::mutex g_sdlMutex;
std::size_t g_sdlWindowCount = 0;

SDL_HitTestResult SDLCALL customChromeHitTest(SDL_Window* window, const SDL_Point* point, void*)
{
    int width = 0, height = 0;
    SDL_GetWindowSize(window, &width, &height);
    constexpr int edge = 6;
    const bool left = point->x < edge, right = point->x >= width - edge;
    const bool top = point->y < edge, bottom = point->y >= height - edge;
    if (top && left) return SDL_HITTEST_RESIZE_TOPLEFT;
    if (top && right) return SDL_HITTEST_RESIZE_TOPRIGHT;
    if (bottom && left) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
    if (bottom && right) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    if (top) return SDL_HITTEST_RESIZE_TOP;
    if (bottom) return SDL_HITTEST_RESIZE_BOTTOM;
    if (left) return SDL_HITTEST_RESIZE_LEFT;
    if (right) return SDL_HITTEST_RESIZE_RIGHT;
    // Keep the visible ImGui header interactive. Only its empty bottom strip
    // acts as the drag handle; hit-test draggable areas consume mouse clicks.
    if (point->y >= 40 && point->y < 44 && point->x < width - 108)
        return SDL_HITTEST_DRAGGABLE;
    return SDL_HITTEST_NORMAL;
}

void releaseSdlVideo()
{
    std::lock_guard lock(g_sdlMutex);
    if (g_sdlWindowCount > 0 && --g_sdlWindowCount == 0) SDL_Quit();
}
}

void setSdlWindowIcon(SDL_Window* window, const std::filesystem::path& path)
{
    if (window == nullptr || path.empty()) return;
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&image, path.string().c_str())) return;
    image.format = PNG_FORMAT_RGBA;
    std::vector<png_byte> pixels(PNG_IMAGE_SIZE(image));
    if (png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr)) {
        if (SDL_Surface* surface = SDL_CreateSurfaceFrom(static_cast<int>(image.width),
                static_cast<int>(image.height), SDL_PIXELFORMAT_RGBA32, pixels.data(),
                static_cast<int>(image.width * 4))) {
            SDL_SetWindowIcon(window, surface);
            SDL_DestroySurface(surface);
        }
    }
    png_image_free(&image);
}

Window::Window(const WindowConfig& config)
{
    m_startMaximized = config.startMaximized;
    {
        std::lock_guard lock(g_sdlMutex);
        if (g_sdlWindowCount == 0 && !SDL_Init(SDL_INIT_VIDEO))
            throw std::runtime_error(std::string("SDL_Init failed: ") + SDL_GetError());
        ++g_sdlWindowCount;
    }

    SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE;
    if (config.customTitleBar) flags |= SDL_WINDOW_BORDERLESS;
    if (config.highPixelDensity) {
        flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
    }
    if (config.startHidden) flags |= SDL_WINDOW_HIDDEN;

    m_window = SDL_CreateWindow(config.title.c_str(), config.width, config.height, flags);
    if (m_window == nullptr) {
        const std::string error = SDL_GetError();
        releaseSdlVideo();
        throw std::runtime_error("SDL_CreateWindow failed: " + error);
    }
    if (config.customTitleBar) SDL_SetWindowHitTest(m_window, customChromeHitTest, nullptr);
    if (!config.startHidden && m_startMaximized) {
        SDL_MaximizeWindow(m_window);
        m_startMaximized = false;
    }
}

Window::~Window()
{
    if (m_window != nullptr) {
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
    }
    releaseSdlVideo();
}

void Window::pixelSize(int& width, int& height) const
{
    width = 0;
    height = 0;
    if (m_window != nullptr) {
        SDL_GetWindowSizeInPixels(m_window, &width, &height);
    }
}

bool Window::minimized() const
{
    return m_window == nullptr || (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) != 0;
}

void Window::setTitle(std::string_view title)
{
    if (m_window != nullptr) {
        SDL_SetWindowTitle(m_window, std::string(title).c_str());
    }
}

void Window::setIcon(const std::filesystem::path& path)
{
    setSdlWindowIcon(m_window, path);
}

void Window::show()
{
    if (m_window != nullptr) {
        SDL_ShowWindow(m_window);
        if (m_startMaximized) {
            SDL_MaximizeWindow(m_window);
            m_startMaximized = false;
        }
    }
}

} // namespace vc
