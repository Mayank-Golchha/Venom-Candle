#include "ui/TradingBuddy.h"

#include "core/UserPaths.h"

#include <imgui.h>
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

#include "pine/compiler.hpp"
#include "pine/engine.hpp"

namespace vc {
namespace {
constexpr const char* kProviders[] = {"OpenAI", "OpenRouter", "Claude", "Custom OpenAI-compatible"};
constexpr const char* kProviderIds[] = {"openai", "openrouter", "claude", "custom"};
constexpr const char* kDefaultUrls[] = {"https://api.openai.com/v1", "https://openrouter.ai/api/v1",
                                        "https://api.anthropic.com", ""};
constexpr const char* kDefaultModels[] = {"gpt-4o-mini", "openai/gpt-4o-mini", "claude-3-5-haiku-latest", ""};

std::string jsonEscape(const std::string& value)
{
    std::string out; out.reserve(value.size() + 8);
    for (unsigned char c : value) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default: if (c >= 0x20) out.push_back(static_cast<char>(c)); break;
        }
    }
    return out;
}

std::string jsonStringField(const std::string& json, const std::string& key)
{
    const std::string needle = "\"" + key + "\"";
    std::size_t p = json.find(needle);
    if (p == std::string::npos || (p = json.find(':', p + needle.size())) == std::string::npos) return {};
    p = json.find('"', p + 1);
    if (p == std::string::npos) return {};
    std::string out;
    for (++p; p < json.size(); ++p) {
        char c = json[p];
        if (c == '"') return out;
        if (c == '\\' && p + 1 < json.size()) {
            c = json[++p];
            if (c == 'n') out.push_back('\n'); else if (c == 'r') out.push_back('\r');
            else if (c == 't') out.push_back('\t'); else out.push_back(c);
        } else out.push_back(c);
    }
    return {};
}

size_t receiveBody(char* data, size_t size, size_t count, void* context)
{
    static_cast<std::string*>(context)->append(data, size * count); return size * count;
}

struct BuddyMessage { std::string role; std::string text; };
struct HttpCall { std::string url, body; std::vector<std::string> headers; };

std::string normalizedEndpoint(std::string baseUrl, bool claude)
{
    while (!baseUrl.empty() && baseUrl.back() == '/') baseUrl.pop_back();
    const std::string fullPath = claude ? "/v1/messages" : "/chat/completions";
    if (baseUrl.size() >= fullPath.size() &&
        baseUrl.compare(baseUrl.size() - fullPath.size(), fullPath.size(), fullPath) == 0)
        return baseUrl;
    if (claude) {
        if (baseUrl.size() >= 3 && baseUrl.compare(baseUrl.size() - 3, 3, "/v1") == 0)
            return baseUrl + "/messages";
        return baseUrl + "/v1/messages";
    }
    if (baseUrl.size() >= 3 && baseUrl.compare(baseUrl.size() - 3, 3, "/v1") == 0)
        return baseUrl + "/chat/completions";
    return baseUrl + "/v1/chat/completions";
}

class LlmProviderAdapter {
public:
    virtual ~LlmProviderAdapter() = default;
    virtual HttpCall makeCall(const std::string& model, const std::string& baseUrl,
                              const std::string& apiKey, const std::vector<BuddyMessage>& messages) const = 0;
    virtual std::string getText(const std::string& response) const = 0;
};

class OpenAiCompatibleAdapter final : public LlmProviderAdapter {
public:
    HttpCall makeCall(const std::string& model, const std::string& baseUrl,
                      const std::string& apiKey, const std::vector<BuddyMessage>& messages) const override
    {
        HttpCall call; call.url = normalizedEndpoint(baseUrl, false);
        std::ostringstream body;
        body << "{\"model\":\"" << jsonEscape(model) << "\",\"max_tokens\":1024,\"messages\":[";
        for (std::size_t i = 0; i < messages.size(); ++i) {
            if (i) body << ',';
            body << "{\"role\":\"" << messages[i].role << "\",\"content\":\"" << jsonEscape(messages[i].text) << "\"}";
        }
        body << "]}"; call.body = body.str();
        call.headers = {"Content-Type: application/json", "Authorization: Bearer " + apiKey};
        return call;
    }
    std::string getText(const std::string& response) const override { return jsonStringField(response, "content"); }
};

class ClaudeAdapter final : public LlmProviderAdapter {
public:
    HttpCall makeCall(const std::string& model, const std::string& baseUrl,
                      const std::string& apiKey, const std::vector<BuddyMessage>& messages) const override
    {
        HttpCall call; call.url = normalizedEndpoint(baseUrl, true);
        std::ostringstream body, system;
        body << "{\"model\":\"" << jsonEscape(model) << "\",\"max_tokens\":1024,\"messages\":[";
        bool first = true;
        for (const auto& message : messages) {
            if (message.role == "system") { if (system.tellp() > 0) system << "\\n\\n"; system << jsonEscape(message.text); continue; }
            if (message.role != "user" && message.role != "assistant") continue;
            if (!first) body << ',';
            first = false;
            body << "{\"role\":\"" << message.role << "\",\"content\":\"" << jsonEscape(message.text) << "\"}";
        }
        body << "]";
        if (system.tellp() > 0) body << ",\"system\":\"" << system.str() << "\"";
        body << '}'; call.body = body.str();
        call.headers = {"Content-Type: application/json", "x-api-key: " + apiKey,
                        "anthropic-version: 2023-06-01"};
        return call;
    }
    std::string getText(const std::string& response) const override { return jsonStringField(response, "text"); }
};

std::string callProvider(const std::string& provider, const std::string& model,
                         const std::string& baseUrl, const std::string& apiKey,
                         const std::vector<BuddyMessage>& messages)
{
    if (apiKey.empty()) return "ERROR: Enter an API key in Trading Buddy Config.";
    if (baseUrl.empty()) return "ERROR: Enter an API URL in Trading Buddy Config.";
    const ClaudeAdapter claude;
    const OpenAiCompatibleAdapter compatible;
    const LlmProviderAdapter& adapter = provider == "claude" ? static_cast<const LlmProviderAdapter&>(claude)
                                                              : static_cast<const LlmProviderAdapter&>(compatible);
    const HttpCall call = adapter.makeCall(model, baseUrl, apiKey, messages);
    CURL* curl = curl_easy_init(); if (!curl) return "ERROR: Could not initialize HTTP client.";
    std::string response;
    curl_slist* headers = nullptr;
    for (const auto& header : call.headers) headers = curl_slist_append(headers, header.c_str());
    curl_easy_setopt(curl, CURLOPT_URL, call.url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, call.body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(call.body.size()));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receiveBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 100L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    const CURLcode code = curl_easy_perform(curl);
    long status = 0; curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers); curl_easy_cleanup(curl);
    if (code != CURLE_OK) return std::string("ERROR: ") + curl_easy_strerror(code);
    if (status < 200 || status >= 300) {
        const std::string detail = jsonStringField(response, "message");
        return std::string("ERROR: Provider returned HTTP ") + std::to_string(status) + ": " +
            (detail.empty() ? response : detail);
    }
    const std::string text = adapter.getText(response);
    return text.empty() ? "ERROR: The provider returned an empty response." : text;
}

std::string trimLower(std::string value)
{
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    value = value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string extractPineCode(std::string value)
{
    const auto fence = value.find("```");
    if (fence != std::string::npos) {
        const auto start = value.find('\n', fence);
        const auto end = start == std::string::npos ? std::string::npos : value.find("```", start + 1);
        if (start != std::string::npos && end != std::string::npos)
            value = value.substr(start + 1, end - start - 1);
    }
    while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ')) value.pop_back();
    const auto start = value.find_first_not_of(" \t\r\n");
    return start == std::string::npos ? std::string{} : value.substr(start);
}

std::string pineScriptName(const std::string& source)
{
    const auto call = source.find("indicator(");
    if (call != std::string::npos) {
        const auto firstQuote = source.find_first_of("\"'", call + 10);
        if (firstQuote != std::string::npos) {
            const auto lastQuote = source.find(source[firstQuote], firstQuote + 1);
            if (lastQuote != std::string::npos && lastQuote > firstQuote + 1)
                return source.substr(firstQuote + 1, std::min<std::size_t>(lastQuote - firstQuote - 1, 63));
        }
    }
    return "AI Indicator";
}

std::string keepPineIndicatorName(std::string source, const std::string& name)
{
    const auto call = source.find("indicator(");
    if (call == std::string::npos) return source;
    const auto quote = source.find_first_of("\"'", call + 10);
    if (quote == std::string::npos) return source;
    const auto end = source.find(source[quote], quote + 1);
    if (end == std::string::npos) return source;
    source.replace(quote + 1, end - quote - 1, name);
    return source;
}

struct AgentOutcome {
    std::string text;
    std::optional<TradingBuddy::GeneratedIndicator> indicator;
};

// Some errors are only reported when the Pine engine executes the program.
// Exercise both bullish and bearish bars before installing an AI indicator.
std::string validatePineExecution(const std::shared_ptr<pine::Program>& program)
{
    std::vector<pine::Bar> bars;
    bars.reserve(512);
    double previous = 100.0;
    for (int i = 0; i < 512; ++i) {
        pine::Bar bar;
        bar.open = previous;
        bar.close = 100.0 + std::sin(i * 0.31) * 3.0 + i * 0.01;
        bar.high = std::max(bar.open, bar.close) + 0.4;
        bar.low = std::min(bar.open, bar.close) - 0.4;
        bar.volume = 1000.0 + i * 3.0;
        bar.time = 1'704'067'200LL + static_cast<std::int64_t>(i) * 3600;
        bar.setOrderFlow(bar.volume * 0.6, bar.volume * 0.4);
        bars.push_back(bar);
        previous = bar.close;
    }
    pine::Engine engine(program);
    engine.run(bars);
    if (!engine.hasErrors()) return {};
    std::ostringstream diagnostics;
    engine.diagnostics().print(diagnostics);
    return diagnostics.str().empty() ? "Pine runtime validation failed." : diagnostics.str();
}

AgentOutcome handleBuddyRequest(const std::string& provider, const std::string& model,
                                const std::string& baseUrl, const std::string& apiKey,
                                const std::vector<BuddyMessage>& history,
                                const std::optional<TradingBuddy::GeneratedIndicator>& currentIndicator)
{
    if (history.empty()) return {"", std::nullopt};
    const std::string userRequest = history.back().text;
    const std::vector<BuddyMessage> classifyMessages{
        {"system", "Classify the user's latest request. Is the user asking to create, write, modify, or add a custom chart indicator? Reply with exactly YES or NO and no other text."},
        {"user", userRequest}};
    const std::string classification = callProvider(provider, model, baseUrl, apiKey, classifyMessages);
    if (classification.rfind("ERROR: ", 0) == 0) return {classification, std::nullopt};
    const std::string decision = trimLower(classification);
    if (decision.rfind("no", 0) == 0) {
        auto messages = history;
        messages.insert(messages.begin(), {"system", "You are Trading Buddy, a concise assistant inside a trading charting app. Answer the user clearly. Do not claim to have placed trades."});
        return {callProvider(provider, model, baseUrl, apiKey, messages), std::nullopt};
    }
    if (decision.rfind("yes", 0) != 0)
        return {"ERROR: The model did not return a clear YES or NO classification.", std::nullopt};

    bool modifyingCurrent = false;
    if (currentIndicator) {
        std::ostringstream recentChat;
        const std::size_t start = history.size() > 8 ? history.size() - 8 : 0;
        for (std::size_t i = start; i < history.size(); ++i)
            recentChat << (history[i].role == "user" ? "User: " : "Buddy: ") << history[i].text << '\n';
        const std::vector<BuddyMessage> editClassification{
            {"system", "Classify the user's latest indicator request as MODIFY or NEW. Reply with exactly one word. MODIFY means edit the existing AI-generated indicator described below; NEW means create a separate indicator. Resolve conversational references such as 'it', 'this', 'change it', or 'now make it' as MODIFY when they refer to the existing indicator."},
            {"user", "Current AI-generated indicator: " + currentIndicator->name + "\n\nRecent chat:\n" + recentChat.str() + "\nLatest request:\n" + userRequest}};
        const std::string editDecision = trimLower(callProvider(provider, model, baseUrl, apiKey, editClassification));
        if (editDecision.rfind("error:", 0) == 0) return {editDecision, std::nullopt};
        modifyingCurrent = editDecision.rfind("modify", 0) == 0;
    }

    const std::string pineInstructions =
        "You write indicators for Venom Candle's custom PineScript engine. Return only complete Pine source code, without markdown fences or commentary. "
        "Use //@version=6 and indicator(\"Name\", overlay=true|false); do not use strategy(), imports, or unsupported TradingView-only APIs. "
        "The compiler supports numeric/string/bool expressions, assignments, functions, if/else, loops, ternary expressions, tuples, series history such as close[1], and persistent var. "
        "Available chart series: open, high, low, close, volume, hl2, hlc3, ohlc4, time, bar_index, buy_volume, sell_volume, delta, delta_percent. "
        "time is a series value in this engine. Never call time() or time(...). Use time directly for timestamps. "
        "Supported namespaces include ta.sma, ta.ema, ta.rma, ta.wma, ta.rsi, ta.atr, ta.macd, ta.bb, ta.stoch, ta.cci, ta.dmi, ta.supertrend, ta.vwap, ta.crossover, ta.crossunder, ta.highest, ta.lowest, ta.change, ta.roc; math.*; input.*; color.*; and plot, hline, bgcolor, plotshape, alertcondition. "
        "Pine drawing objects are represented by the engine but may not render as chart drawings. Prefer plots and supported built-ins. Keep the script concise and use only signatures supported by standard Pine v5/v6 conventions. "
        "For order-flow indicators, use buy_volume, sell_volume, delta, and delta_percent. Always include at least one plot or hline so the indicator has visible output.";
    std::string retryContext = modifyingCurrent
        ? "Modify the existing indicator below to satisfy the user's latest request. Preserve its title exactly and keep any existing behavior the user did not ask to change.\n\nExisting indicator title: " + currentIndicator->name + "\nExisting complete Pine source:\n" + currentIndicator->source + "\n\nLatest user request:\n" + userRequest
        : "Create a new, separate indicator for the user's request. Do not overwrite the previously created indicator.\n\nUser request:\n" + userRequest;
    const std::string initialContext = retryContext;
    std::string lastFailure;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const std::vector<BuddyMessage> generationMessages{
            {"system", pineInstructions}, {"user", retryContext}};
        const std::string generated = callProvider(provider, model, baseUrl, apiKey, generationMessages);
        if (generated.rfind("ERROR: ", 0) == 0) return {generated, std::nullopt};
        std::string source = extractPineCode(generated);
        if (modifyingCurrent) source = keepPineIndicatorName(std::move(source), currentIndicator->name);
        const std::string name = pineScriptName(source);
        pine::CompileResult compiled;
        std::string failure;
        try {
            compiled = pine::compile(source, name);
            if (compiled.ok()) failure = validatePineExecution(compiled.program);
            else {
                std::ostringstream diagnostics;
                compiled.diagnostics.print(diagnostics);
                failure = diagnostics.str().empty() ? "Compilation failed." : diagnostics.str();
            }
        }
        catch (const std::exception& error) {
            failure = "Compiler or execution exception: " + std::string(error.what());
        }
        catch (...) { failure = "Unknown compiler or execution exception."; }
        if (compiled.ok() && failure.empty())
            return {"", TradingBuddy::GeneratedIndicator{name, source,
                modifyingCurrent ? currentIndicator->name : std::string{}, std::move(compiled.program)}};
        lastFailure = failure;
        retryContext = initialContext + "\n\nThe previous script failed compilation or execution. Fix every diagnostic below. Return the full corrected script only.\n" + failure + "\nPrevious code:\n" + source;
    }
    return {"ERROR: The indicator still failed validation after 3 attempts. It was not added.\n" + lastFailure, std::nullopt};
}
}

TradingBuddy::TradingBuddy() { loadSettings(); }

void TradingBuddy::loadSettings()
{
    std::ifstream file(userDataDirectory() / "config" / "trading_buddy.cfg", std::ios::binary);
    if (!file) { std::copy_n(kDefaultModels[0], std::char_traits<char>::length(kDefaultModels[0]), m_model.data()); std::copy_n(kDefaultUrls[0], std::char_traits<char>::length(kDefaultUrls[0]), m_baseUrl.data()); return; }
    std::string line;
    while (std::getline(file, line)) {
        const auto split = line.find('='); if (split == std::string::npos) continue;
        const std::string key = line.substr(0, split), value = line.substr(split + 1);
        if (key == "provider") m_provider = std::clamp(std::atoi(value.c_str()), 0, 3);
        else if (key == "model") std::snprintf(m_model.data(), m_model.size(), "%s", value.c_str());
        else if (key == "url") std::snprintf(m_baseUrl.data(), m_baseUrl.size(), "%s", value.c_str());
        else if (key == "api_key") std::snprintf(m_apiKey.data(), m_apiKey.size(), "%s", value.c_str());
    }
}

void TradingBuddy::saveSettings() const
{
    std::error_code ec; const auto dir = userDataDirectory() / "config"; std::filesystem::create_directories(dir, ec);
    std::ofstream file(dir / "trading_buddy.cfg", std::ios::binary | std::ios::trunc);
    if (!file) return;
    file << "provider=" << m_provider << '\n' << "model=" << m_model.data() << '\n'
         << "url=" << m_baseUrl.data() << '\n' << "api_key=" << m_apiKey.data() << '\n';
}

void TradingBuddy::sendMessage()
{
    if (m_pending.valid() && m_pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const std::string prompt = m_input.data();
    if (prompt.empty()) return;
    m_messages.push_back({"user", prompt}); m_input[0] = '\0'; m_status = "Sending request...";
    const std::string provider = kProviderIds[m_provider], model = m_model.data(), baseUrl = m_baseUrl.data(), apiKey = m_apiKey.data();
    const auto currentIndicator = m_currentIndicator;
    std::vector<BuddyMessage> messages; messages.reserve(m_messages.size());
    for (const auto& message : m_messages) messages.push_back({message.role, message.text});
    std::vector<BuddyMessage> history; history.reserve(messages.size());
    for (const auto& message : messages) history.push_back({message.role, message.text});
    m_pending = std::async(std::launch::async, [provider, model, baseUrl, apiKey, history, currentIndicator]() {
        const AgentOutcome result = handleBuddyRequest(provider, model, baseUrl, apiKey, history, currentIndicator);
        return Response{result.text, result.indicator};
    });
}

std::optional<TradingBuddy::GeneratedIndicator> TradingBuddy::takeGeneratedIndicator()
{
    return std::exchange(m_readyIndicator, std::nullopt);
}

void TradingBuddy::indicatorAdded(GeneratedIndicator indicator)
{
    m_status.clear();
    const bool updated = !indicator.replaceName.empty();
    const std::string name = indicator.name;
    m_currentIndicator = std::move(indicator);
    m_messages.push_back({"assistant", std::string(updated ? "Updated indicator: " : "Added indicator: ") + name});
}

void TradingBuddy::draw(float x, float y, float width, float height, bool& open)
{
    if (m_pending.valid() && m_pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        Response response = m_pending.get();
        if (response.indicator) {
            m_readyIndicator = std::move(response.indicator);
            m_status = "Adding compiled indicator to chart...";
        } else if (response.text.rfind("ERROR: ", 0) == 0) m_status = response.text;
        else { m_messages.push_back({"assistant", std::move(response.text)}); m_status.clear(); }
    }
    ImGui::SetNextWindowPos({x, y}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({width, height}, ImGuiCond_Always);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    if (!ImGui::Begin("##trading_buddy_panel", nullptr, flags)) { ImGui::End(); return; }
    const ImVec4 clear{0.0f, 0.0f, 0.0f, 0.0f};
    const ImVec4 hover{0.30f, 0.75f, 0.67f, 0.10f};
    const ImVec4 active{0.30f, 0.75f, 0.67f, 0.16f};
    ImGui::PushStyleColor(ImGuiCol_Button, clear);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active);
    ImGui::PushStyleColor(ImGuiCol_Text, m_tab == 0 ? ImVec4{0.50f, 0.91f, 0.82f, 1.0f} : ImGui::GetStyleColorVec4(ImGuiCol_Text));
    if (ImGui::Button("Buddy##buddy_tab", {86.0f, 28.0f})) m_tab = 0;
    if (m_tab == 0) { const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(); ImGui::GetWindowDrawList()->AddLine({a.x + 8.0f, b.y - 1.0f}, {b.x - 8.0f, b.y - 1.0f}, IM_COL32(86, 224, 196, 255), 2.0f); }
    ImGui::PopStyleColor(1);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, m_tab == 1 ? ImVec4{0.50f, 0.91f, 0.82f, 1.0f} : ImGui::GetStyleColorVec4(ImGuiCol_Text));
    if (ImGui::Button("Config##config_tab", {86.0f, 28.0f})) m_tab = 1;
    if (m_tab == 1) { const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(); ImGui::GetWindowDrawList()->AddLine({a.x + 8.0f, b.y - 1.0f}, {b.x - 8.0f, b.y - 1.0f}, IM_COL32(86, 224, 196, 255), 2.0f); }
    ImGui::PopStyleColor(4);
    ImGui::SameLine(ImGui::GetWindowWidth() - 45.0f);
    if (ImGui::Button("x", {30.0f, 28.0f})) open = false;
    ImGui::Separator();
    if (m_tab == 1) {
        ImGui::TextDisabled("MODEL PROVIDER");
        const int previousProvider = m_provider;
        ImGui::Text("Provider");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::Combo("##buddy_provider", &m_provider, kProviders, 4)) {
            const bool wasDefaultUrl = m_provider == previousProvider ||
                std::string(m_baseUrl.data()) == kDefaultUrls[previousProvider];
            const bool wasDefaultModel = m_provider == previousProvider ||
                std::string(m_model.data()) == kDefaultModels[previousProvider];
            if (wasDefaultUrl) std::snprintf(m_baseUrl.data(), m_baseUrl.size(), "%s", kDefaultUrls[m_provider]);
            if (wasDefaultModel) std::snprintf(m_model.data(), m_model.size(), "%s", kDefaultModels[m_provider]);
        }
        ImGui::Text("Model"); ImGui::SetNextItemWidth(-1.0f); ImGui::InputText("##buddy_model", m_model.data(), m_model.size());
        ImGui::Text("API URL"); ImGui::SetNextItemWidth(-1.0f); ImGui::InputText("##buddy_url", m_baseUrl.data(), m_baseUrl.size());
        ImGui::Text("API key"); ImGui::SetNextItemWidth(-1.0f); ImGui::InputText("##buddy_key", m_apiKey.data(), m_apiKey.size(), ImGuiInputTextFlags_Password);
        if (ImGui::Button("Save settings", {-1.0f, 0.0f})) { saveSettings(); m_status = "Settings saved locally."; }
    } else {
        const float inputHeight = 92.0f;
        ImGui::BeginChild("##buddy_messages", {0.0f, -inputHeight}, true, ImGuiWindowFlags_HorizontalScrollbar);
        for (const auto& message : m_messages) {
            ImGui::TextColored(message.role == "user" ? ImVec4{0.4f, 0.75f, 1.0f, 1.0f} : ImVec4{0.45f, 0.85f, 0.62f, 1.0f},
                               "%s", message.role == "user" ? "You" : "Buddy");
            ImGui::TextWrapped("%s", message.text.c_str()); ImGui::Spacing();
        }
        if (!m_status.empty()) ImGui::TextWrapped("%s", m_status.c_str());
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f) ImGui::SetScrollHereY(1.0f);
        ImGui::EndChild();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextMultiline("##buddy_input", m_input.data(), m_input.size(), {0.0f, 58.0f}, ImGuiInputTextFlags_CtrlEnterForNewLine);
        const bool sending = m_pending.valid() && m_pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
        ImGui::SetCursorPosX(std::max(0.0f, ImGui::GetWindowWidth() - 48.0f));
        ImGui::BeginDisabled(sending || m_model[0] == '\0');
        if (ImGui::Button("##buddy_send", {40.0f, 30.0f})) sendMessage();
        const ImVec2 sendMin = ImGui::GetItemRectMin(), sendMax = ImGui::GetItemRectMax();
        const ImVec2 center{(sendMin.x + sendMax.x) * 0.5f, (sendMin.y + sendMax.y) * 0.5f};
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddLine({center.x - 7.0f, center.y}, {center.x + 6.0f, center.y}, IM_COL32_WHITE, 1.8f);
        draw->AddLine({center.x + 1.0f, center.y - 5.0f}, {center.x + 7.0f, center.y}, IM_COL32_WHITE, 1.8f);
        draw->AddLine({center.x + 7.0f, center.y}, {center.x + 1.0f, center.y + 5.0f}, IM_COL32_WHITE, 1.8f);
        ImGui::EndDisabled();
    }
    ImGui::End();
}

} // namespace vc
