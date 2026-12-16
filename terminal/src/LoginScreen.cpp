#include "LoginScreen.h"

#include "Theme.h"
#include "platform/Window.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>

namespace vc::terminal {
namespace {

struct TextureDeleter { void operator()(SDL_Texture* texture) const { if (texture) SDL_DestroyTexture(texture); } };
using Texture = std::unique_ptr<SDL_Texture, TextureDeleter>;

std::string fieldLabel(const CredentialField& field)
{
    return field.label.empty() ? field.key : field.label;
}

std::string urlEncode(std::string_view value)
{
    constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char ch : value) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%'); out.push_back(hex[ch >> 4]); out.push_back(hex[ch & 15]);
        }
    }
    return out;
}

int hexValue(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

std::string urlDecode(std::string_view value)
{
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            const int high = hexValue(value[i + 1]), low = hexValue(value[i + 2]);
            if (high >= 0 && low >= 0) { out.push_back(static_cast<char>((high << 4) | low)); i += 2; continue; }
        }
        out.push_back(value[i] == '+' ? ' ' : value[i]);
    }
    return out;
}

std::map<std::string, std::string> queryValues(std::string_view query)
{
    std::map<std::string, std::string> values;
    while (!query.empty()) {
        const auto amp = query.find('&');
        const auto item = query.substr(0, amp);
        const auto equal = item.find('=');
        values[urlDecode(item.substr(0, equal))] = equal == std::string_view::npos
            ? std::string{} : urlDecode(item.substr(equal + 1));
        if (amp == std::string_view::npos) break;
        query.remove_prefix(amp + 1);
    }
    return values;
}

struct FyersOAuthResult { std::string authCode; std::string error; };

FyersOAuthResult runFyersOAuth(std::string clientId, std::string redirectUri,
                               const std::shared_ptr<std::atomic_bool>& cancelled)
{
    using tcp = boost::asio::ip::tcp;
    FyersOAuthResult result;
    const std::string prefix = "http://127.0.0.1:";
    const std::string localhostPrefix = "http://localhost:";
    std::string_view rest = redirectUri;
    if (rest.starts_with(prefix)) rest.remove_prefix(prefix.size());
    else if (rest.starts_with(localhostPrefix)) rest.remove_prefix(localhostPrefix.size());
    else { result.error = "For automatic Fyers login, set Redirect URI to a registered local URL such as http://127.0.0.1:8765/callback."; return result; }
    const auto slash = rest.find('/');
    const auto portText = rest.substr(0, slash);
    unsigned short port = 0;
    try { const unsigned long parsed = std::stoul(std::string(portText)); if (parsed > 65535) throw std::out_of_range("port"); port = static_cast<unsigned short>(parsed); }
    catch (...) { result.error = "The Fyers Redirect URI must include a valid local port."; return result; }
    const std::string callbackPath = slash == std::string_view::npos ? "/" : std::string(rest.substr(slash));

    try {
        boost::asio::io_context io;
        tcp::acceptor acceptor(io, tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port));
        acceptor.non_blocking(true);
        std::random_device random;
        const std::string state = std::to_string(random()) + std::to_string(random());
        const std::string loginUrl = "https://api-t1.fyers.in/api/v3/generate-authcode?client_id=" +
            urlEncode(clientId) + "&redirect_uri=" + urlEncode(redirectUri) +
            "&response_type=code&state=" + urlEncode(state);
        if (!SDL_OpenURL(loginUrl.c_str())) { result.error = std::string("Could not open Fyers login page: ") + SDL_GetError(); return result; }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(5);
        while (!cancelled->load() && std::chrono::steady_clock::now() < deadline) {
            tcp::socket socket(io);
            boost::system::error_code ec;
            acceptor.accept(socket, ec);
            if (ec == boost::asio::error::would_block || ec == boost::asio::error::try_again) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            if (ec) { result.error = "Could not receive the Fyers login callback: " + ec.message(); return result; }
            boost::asio::streambuf request;
            boost::asio::read_until(socket, request, "\r\n\r\n", ec);
            std::istream input(&request);
            std::string method, target, version;
            input >> method >> target >> version;
            std::string body = "Fyers login callback received. You can close this tab and return to Venom Candle.";
            const std::string response = "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nConnection: close\r\nContent-Length: " +
                std::to_string(body.size()) + "\r\n\r\n" + body;
            boost::asio::write(socket, boost::asio::buffer(response), ec);
            if (method != "GET") continue;
            const auto question = target.find('?');
            if (target.substr(0, question) != callbackPath || question == std::string::npos) continue;
            const auto params = queryValues(std::string_view(target).substr(question + 1));
            const auto stateIt = params.find("state");
            const auto codeIt = params.find("auth_code");
            if (stateIt == params.end() || stateIt->second != state) { result.error = "Fyers login state did not match. Please try again."; return result; }
            if (codeIt == params.end() || codeIt->second.empty()) { result.error = params.contains("message") ? params.at("message") : "Fyers did not return an authorization code."; return result; }
            result.authCode = codeIt->second;
            return result;
        }
        result.error = cancelled->load() ? "Fyers login was cancelled." :
            "Fyers login timed out. Please click Login and try again.";
    } catch (const std::exception& e) {
        result.error = std::string("Could not start Fyers login callback: ") + e.what();
    }
    return result;
}

void centerNext(float width, float height)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2((display.x - width) * 0.5f, (display.y - height) * 0.5f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
}

struct ReplayFileDialogState {
    std::mutex mutex;
    bool complete = false;
    std::string path;
};

void SDLCALL replayFileSelected(void* userdata, const char* const* files, int)
{
    std::unique_ptr<std::shared_ptr<ReplayFileDialogState>> stateHandle(
        static_cast<std::shared_ptr<ReplayFileDialogState>*>(userdata));
    const auto& state = *stateHandle;
    std::lock_guard lock(state->mutex);
    state->path = files && files[0] ? files[0] : "";
    state->complete = true;
}

} // namespace

bool runLoginScreen(const std::filesystem::path& brokersRoot, LoginResult& result)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "[startup] FAILED during login window initialization: " << SDL_GetError() << '\n' << std::flush;
        return false;
    }
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer("Venom Candle | Broker Login", 1120, 760,
                                     SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY,
                                     &window, &renderer)) {
        std::cerr << "[startup] FAILED creating login window: " << SDL_GetError() << '\n' << std::flush;
        SDL_Quit();
        return false;
    }
    vc::setSdlWindowIcon(window, brokersRoot.parent_path() / "VenomCandleChartingLib" /
        "assets" / "appImages" / "venom-candle-64.png");
    const bool rendererVsync = SDL_SetRenderVSync(renderer, 1);
    if (!rendererVsync)
        std::cerr << "[startup] Login renderer VSync unavailable; limiting redraw rate.\n" << std::flush;
    SDL_SetWindowMinimumSize(window, 760, 600);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    theme::apply();
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    const auto brokers = scanBrokers(brokersRoot);
    std::vector<Texture> logos;
    logos.reserve(brokers.size());
    for (const auto& broker : brokers) logos.emplace_back(loadPngTexture(renderer, broker.logoPath));
    std::vector<std::map<std::string, std::string>> values;
    values.reserve(brokers.size());
    for (const auto& broker : brokers) {
        auto savedValues=loadCredentialValues(credentialsPath(broker));
        // A saved one-time code is expired; never carry it forward as if it
        // were a reusable TOTP secret.
        if (broker.id=="angelone") savedValues.erase("totp");
        values.push_back(std::move(savedValues));
    }

    int selected = -1;
    bool advanced = false;
    bool done = false;
    bool accepted = false;
    bool replayInfoRequested = false;
    std::string message;
    std::future<FyersOAuthResult> fyersOAuth;
    auto cancelFyersOAuth = std::make_shared<std::atomic_bool>(false);
    bool fyersOAuthPending = false;
    auto replayFileDialog = std::make_shared<ReplayFileDialogState>();
    bool replayFileDialogPending = false;
    const auto start = std::chrono::steady_clock::now();

    while (!done) {
        if (replayFileDialogPending) {
            std::lock_guard lock(replayFileDialog->mutex);
            if (replayFileDialog->complete) {
                replayFileDialogPending = false;
                replayFileDialog->complete = false;
                if (!replayFileDialog->path.empty()) {
                    result.brokerId = "replay";
                    result.values["file_path"] = std::move(replayFileDialog->path);
                    accepted = done = true;
                } else message = "No CSV file selected.";
            }
        }
        const auto frameStart = std::chrono::steady_clock::now();
        if (fyersOAuthPending && fyersOAuth.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto auth = fyersOAuth.get();
            fyersOAuthPending = false;
            if (!auth.authCode.empty()) {
                values[static_cast<std::size_t>(selected)]["auth_code"] = auth.authCode;
                result.brokerId = brokers[static_cast<std::size_t>(selected)].id;
                result.values = values[static_cast<std::size_t>(selected)];
                accepted = done = true;
            } else message = auth.error;
        }
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) done = true;
        }
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
            SDL_Delay(100);
            continue;
        }
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        const ImVec2 display = ImGui::GetIO().DisplaySize;
        auto* background = ImGui::GetBackgroundDrawList();
        theme::backdrop(background, ImVec2(0, 0), display,
            std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count());

        if (selected < 0) {
            centerNext(std::min(920.0f, display.x - 40.0f), std::min(600.0f, display.y - 40.0f));
            ImGui::Begin("##broker-picker", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
            theme::centeredText(ImGui::GetWindowPos(), ImGui::GetWindowSize().x,
                                ImGui::GetWindowPos().y + 18.0f, "VENOM CANDLE", theme::kText, 28.0f);
            theme::centeredText(ImGui::GetWindowPos(), ImGui::GetWindowSize().x,
                                ImGui::GetWindowPos().y + 58.0f, "Choose your broker to continue", theme::kTextMuted, 16.0f);
            ImGui::SetCursorPosY(115.0f);
            const float cardWidth = 255.0f;
            const float gap = 20.0f;
            const int columns = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (cardWidth + gap)));
            for (std::size_t i = 0; i < brokers.size(); ++i) {
                if (i % static_cast<std::size_t>(columns) != 0) ImGui::SameLine(0.0f, gap);
                ImGui::PushID(static_cast<int>(i));
                ImGui::BeginGroup();
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(theme::kSurface));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 14.0f);
                ImGui::BeginChild("broker-card", ImVec2(cardWidth, 200.0f), ImGuiChildFlags_Borders,
                                  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
                const ImVec2 cardPos = ImGui::GetCursorScreenPos();
                if (logos[i]) {
                    float logoWidth = 0.0f;
                    float logoHeight = 0.0f;
                    if (SDL_GetTextureSize(logos[i].get(), &logoWidth, &logoHeight) &&
                        logoWidth > 0.0f && logoHeight > 0.0f) {
                        const float logoScale = std::min(76.0f / logoWidth, 76.0f / logoHeight);
                        const ImVec2 logoSize(logoWidth * logoScale, logoHeight * logoScale);
                        ImGui::SetCursorPos(ImVec2((cardWidth - logoSize.x) * 0.5f,
                                                   18.0f + (76.0f - logoSize.y) * 0.5f));
                        ImGui::Image((ImTextureID)logos[i].get(), logoSize);
                    } else {
                        ImGui::SetCursorPos(ImVec2(83, 18));
                        ImGui::Dummy(ImVec2(76, 76));
                    }
                } else {
                    ImGui::SetCursorPos(ImVec2(83, 18));
                    ImGui::Dummy(ImVec2(76, 76));
                    ImGui::GetWindowDrawList()->AddText(ImVec2(cardPos.x + 85, cardPos.y + 40), theme::kAccent,
                                                        brokers[i].name.substr(0, 1).c_str());
                }
                ImGui::SetCursorPosY(105);
                ImGui::SetCursorPosX(15);
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::kText), "%s", brokers[i].name.c_str());
                ImGui::SetCursorPosX(15);
                ImGui::TextWrapped("%s", brokers[i].tagline.c_str());
                ImGui::SetCursorPosX(15);
                if (brokers[i].supported) {
                    if (theme::accentButton("Connect", ImVec2(210, 34))) { selected = static_cast<int>(i); message.clear(); }
                } else {
                    ImGui::BeginDisabled(); ImGui::Button("Unavailable", ImVec2(210, 34)); ImGui::EndDisabled();
                }
                ImGui::EndChild();
                ImGui::PopStyleVar(); ImGui::PopStyleColor();
                ImGui::EndGroup();
                ImGui::PopID();
            }
            if (brokers.size() % static_cast<std::size_t>(columns) != 0)
                ImGui::SameLine(0.0f, gap);
            ImGui::BeginGroup();
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(theme::kSurface));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 14.0f);
            ImGui::BeginChild("replay-mode-card", ImVec2(cardWidth, 200.0f), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            const ImVec2 replayCardPos = ImGui::GetCursorScreenPos();
            ImDrawList* replayDraw = ImGui::GetWindowDrawList();
            const ImVec2 replayCardWindowPos = ImGui::GetWindowPos();
            const ImVec2 iconCenter(replayCardWindowPos.x + ImGui::GetWindowSize().x * 0.5f,
                                    replayCardPos.y + 55.0f);
            replayDraw->AddCircleFilled(iconCenter, 38.0f, IM_COL32(35, 15, 22, 255), 48);
            replayDraw->AddCircle(iconCenter, 35.0f, theme::kAccent, 48, 2.5f);
            for (int mark = 0; mark < 12; ++mark) {
                const float angle = static_cast<float>(mark) * 0.523599f;
                const ImVec2 outer(iconCenter.x + std::cos(angle) * 28.0f,
                                   iconCenter.y + std::sin(angle) * 28.0f);
                const ImVec2 inner(iconCenter.x + std::cos(angle) * 24.0f,
                                   iconCenter.y + std::sin(angle) * 24.0f);
                replayDraw->AddLine(outer, inner, IM_COL32(239, 143, 153, 220), 1.5f);
            }
            replayDraw->AddTriangleFilled(
                ImVec2(iconCenter.x - 7.0f, iconCenter.y - 12.0f),
                ImVec2(iconCenter.x - 7.0f, iconCenter.y + 12.0f),
                ImVec2(iconCenter.x + 13.0f, iconCenter.y), theme::kAccentHot);

            ImGui::SetCursorPos(ImVec2(218.0f, 10.0f));
            const ImVec2 infoPos = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("replay-info", ImVec2(22.0f, 22.0f));
            const bool infoHovered = ImGui::IsItemHovered();
            const ImVec2 infoCenter(infoPos.x + 11.0f, infoPos.y + 11.0f);
            replayDraw->AddCircleFilled(infoCenter, 9.0f,
                                        infoHovered ? theme::kAccent : theme::kSurfaceHot, 24);
            replayDraw->AddCircle(infoCenter, 9.0f, IM_COL32(160, 165, 178, 230), 24, 1.2f);
            const ImVec2 infoTextSize = ImGui::CalcTextSize("i");
            replayDraw->AddText(ImVec2(infoCenter.x - infoTextSize.x * 0.5f,
                                       infoCenter.y - infoTextSize.y * 0.5f), theme::kText, "i");
            if (infoHovered) ImGui::SetTooltip("Replay Mode file format and details");
            if (ImGui::IsItemClicked()) replayInfoRequested = true;
            ImGui::SetCursorPosY(105.0f);
            ImGui::SetCursorPosX(15.0f);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::kText), "Replay Mode");
            ImGui::SetCursorPosX(15.0f);
            ImGui::TextWrapped("Play ticks from a CSV file.");
            ImGui::SetCursorPosX(15.0f);
            if (theme::accentButton("Connect", ImVec2(210.0f, 34.0f))) {
                if (!replayFileDialogPending) {
                    static const SDL_DialogFileFilter filters[] = {{"CSV files", "csv"}, {"All files", "*"}};
                    replayFileDialogPending = true;
                    SDL_ShowOpenFileDialog(replayFileSelected,
                        new std::shared_ptr<ReplayFileDialogState>(replayFileDialog), window,
                        filters, 2, nullptr, false);
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            ImGui::EndGroup();
            if (replayInfoRequested) {
                ImGui::OpenPopup("Replay Mode info");
                replayInfoRequested = false;
            }
            if (ImGui::BeginPopupModal("Replay Mode info", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::kAccent), "Replay Mode");
                ImGui::TextWrapped("Load a local CSV tick file and replay it offline in the chart.");
                ImGui::Separator();
                ImGui::TextUnformatted("Required CSV columns:");
                ImGui::TextWrapped("time,ltp,top_bid,top_ask,ask_vol,bid_vol,trade_qty,recv_ts");
                ImGui::Spacing();
                ImGui::TextUnformatted("Example row:");
                ImGui::TextWrapped("2026-11-04 09:15:09.000,6544.5,6538.0,6540.0,98,1,689,1793763909.649");
                ImGui::Spacing();
                ImGui::TextWrapped("recv_ts is Unix time in seconds and sets tick timing. Playback controls appear with the chart.");
                ImGui::Spacing();
                if (theme::accentButton("Close", ImVec2(100.0f, 32.0f))) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            if (brokers.empty()) {
                ImGui::SetCursorPosY(140.0f);
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::kTextMuted),
                                   "No broker folders with credentials.json were found.");
            }
            ImGui::End();
        } else {
            const auto& broker = brokers[static_cast<std::size_t>(selected)];
            centerNext(std::min(620.0f, display.x - 40.0f), std::min(650.0f, display.y - 40.0f));
            ImGui::Begin("##broker-login", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
            ImGui::BeginChild("login-panel", ImVec2(0, 0), ImGuiChildFlags_Borders);
            ImGui::SetCursorPos(ImVec2(28, 24));
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::kAccent), "BROKER AUTHENTICATION");
            ImGui::SetCursorPosX(28);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::kText), "%s", broker.name.c_str());
            ImGui::SetCursorPosX(28);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::kTextMuted), "Credentials are stored in this broker's local credentials.json.");
            ImGui::SetCursorPos(ImVec2(28, 110));
            ImGui::BeginChild("fields", ImVec2(-28, -100), ImGuiChildFlags_None);
            for (const auto& field : broker.fields) {
                if (broker.id == "fyers" && (field.key == "access_token" ||
                    field.key == "auth_code" || field.key == "refresh_token")) continue;
                if (field.advanced && !advanced) continue;
                ImGui::PushID(field.key.c_str());
                ImGui::TextUnformatted(fieldLabel(field).c_str());
                auto& value = values[static_cast<std::size_t>(selected)][field.key];
                std::array<char, 2048> buffer{};
                std::copy_n(value.data(), std::min(value.size(), buffer.size() - 1), buffer.data());
                ImGuiInputTextFlags flags = field.secret ? ImGuiInputTextFlags_Password : ImGuiInputTextFlags_None;
                if (ImGui::InputText(("##" + field.key).c_str(), buffer.data(), buffer.size(), flags)) value = buffer.data();
                if (!field.hint.empty()) ImGui::TextDisabled("%s", field.hint.c_str());
                ImGui::Spacing();
                ImGui::PopID();
            }
            ImGui::EndChild();
            ImGui::SetCursorPos(ImVec2(28, ImGui::GetWindowHeight() - 70));
            if (fyersOAuthPending) ImGui::BeginDisabled();
            if (theme::ghostButton("Back", ImVec2(110, 38))) { selected = -1; message.clear(); }
            ImGui::SameLine();
            if (ImGui::Button(advanced ? "Hide advanced" : "Advanced", ImVec2(140, 38))) advanced = !advanced;
            if (fyersOAuthPending) ImGui::EndDisabled();
            ImGui::SameLine();
            if (fyersOAuthPending) {
                ImGui::BeginDisabled(); theme::accentButton("Waiting for Fyers...", ImVec2(190, 38)); ImGui::EndDisabled();
            } else if (theme::accentButton("Login", ImVec2(190, 38))) {
                bool requiredPresent = true;
                for (const auto& field : broker.fields) if (field.required && values[static_cast<std::size_t>(selected)][field.key].empty()) requiredPresent = false;
                if (requiredPresent) {
                    if (broker.id == "fyers") {
                        auto& credentials = values[static_cast<std::size_t>(selected)];
                        // This button always performs a fresh browser login. Do
                        // not let a saved daily token short-circuit the auth-code exchange.
                        credentials.erase("access_token");
                        credentials.erase("refresh_token");
                        credentials.erase("auth_code");
                        const std::string clientId = credentials["client_id"];
                        const std::string redirectUri = credentials["redirect_uri"];
                        message = "Opening Fyers login in your browser. Complete login there...";
                        fyersOAuthPending = true;
                        cancelFyersOAuth->store(false);
                        fyersOAuth = std::async(std::launch::async, [clientId, redirectUri, cancelFyersOAuth] {
                            return runFyersOAuth(clientId, redirectUri, cancelFyersOAuth);
                        });
                        ImGui::EndChild();
                        ImGui::End();
                        goto login_frame_end;
                    }
                    result.brokerId = broker.id;
                    result.values = values[static_cast<std::size_t>(selected)];
                    accepted = done = true;
                } else message = "Fill in the required fields to continue.";
            }
            if (!message.empty()) {
                ImGui::SameLine();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(theme::kAccentHot), "%s", message.c_str());
            }
            ImGui::EndChild();
            ImGui::End();
        }

login_frame_end:
        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 8, 8, 11, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
        if (!rendererVsync) {
            const auto elapsed = std::chrono::steady_clock::now() - frameStart;
            constexpr auto frameBudget = std::chrono::milliseconds(16);
            if (elapsed < frameBudget)
                SDL_Delay(static_cast<Uint32>(std::chrono::duration_cast<std::chrono::milliseconds>(frameBudget - elapsed).count()));
        }
    }

    cancelFyersOAuth->store(true);
    if (fyersOAuth.valid()) fyersOAuth.wait();
    logos.clear();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return accepted;
}

} // namespace vc::terminal
