#include "engine_api/ApiServer.h"

#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <boost/json.hpp>

#include "pine/compiler.hpp"
#include "pine/engine.hpp"
#include "engine_api/HostBridgeServer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace vc::engine_api {
namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
namespace json = boost::json;
using tcp = asio::ip::tcp;

namespace {
constexpr std::string_view kApiPrefix = "/api/v1";
constexpr std::string_view kCapabilitiesPath = "/api/v1/capabilities";
constexpr std::string_view kRpcPath = "/api/v1/rpc";
constexpr std::string_view kStreamPath = "/api/v1/stream";
constexpr std::size_t kMaxRequestBytes = 1024 * 1024;
constexpr std::size_t kMaxQueuedMessages = 256;
constexpr std::size_t kMaxPineSourceBytes = 256 * 1024;
constexpr std::size_t kMaxPineBars = 2000;
constexpr std::size_t kMaxRegisteredScripts = 128;
std::atomic<std::uint64_t> g_nextSessionId{1};
std::atomic<std::uint64_t> g_nextScriptId{1};
std::mutex g_scriptsMutex;
std::unordered_map<std::string, std::pair<std::string, std::string>> g_scripts;
HostBridgeServer g_hostBridge;
asio::thread_pool g_hostCleanupPool(1);

class StreamEventHub {
public:
    void addSession(const std::string& sessionId)
    {
        std::lock_guard lock(m_mutex);
        m_clients.try_emplace(sessionId);
    }

    void subscribe(const std::string& sessionId, std::string subscriptionId)
    {
        std::lock_guard lock(m_mutex);
        if (auto found = m_clients.find(sessionId); found != m_clients.end())
            found->second.subscriptions.insert(std::move(subscriptionId));
    }

    void unsubscribe(const std::string& sessionId, const std::string& subscriptionId)
    {
        std::lock_guard lock(m_mutex);
        if (auto found = m_clients.find(sessionId); found != m_clients.end())
            found->second.subscriptions.erase(subscriptionId);
    }

    std::vector<std::string> removeSession(const std::string& sessionId)
    {
        std::lock_guard lock(m_mutex);
        std::vector<std::string> subscriptions;
        if (auto found = m_clients.find(sessionId); found != m_clients.end()) {
            subscriptions.assign(found->second.subscriptions.begin(), found->second.subscriptions.end());
            m_clients.erase(found);
        }
        return subscriptions;
    }

    void publishHostEvents()
    {
        for (auto& hostEvent : g_hostBridge.takeEvents()) {
            const auto eventName = hostEvent.if_contains("event");
            const auto payloadValue = hostEvent.if_contains("payload");
            if (!eventName || !eventName->is_string() || !payloadValue || !payloadValue->is_object()) continue;
            const auto& payload = payloadValue->as_object();
            const auto subscription = payload.if_contains("subscription_id");
            if (!subscription || !subscription->is_string()) continue;
            json::object event{{"event", eventName->as_string()}};
            for (const auto& [key, value] : payload) event[key] = value;
            const std::string serialized = json::serialize(event);
            std::lock_guard lock(m_mutex);
            for (auto& [sessionId, client] : m_clients) {
                (void)sessionId;
                if (!client.subscriptions.contains(std::string(subscription->as_string()))) continue;
                if (client.events.size() >= kMaxQueuedMessages) client.events.pop_front();
                client.events.push_back(serialized);
            }
        }
    }

    std::vector<std::string> takeEvents(const std::string& sessionId)
    {
        std::lock_guard lock(m_mutex);
        std::vector<std::string> result;
        const auto found = m_clients.find(sessionId);
        if (found == m_clients.end()) return result;
        result.reserve(found->second.events.size());
        while (!found->second.events.empty()) {
            result.push_back(std::move(found->second.events.front()));
            found->second.events.pop_front();
        }
        return result;
    }

private:
    struct Client {
        std::unordered_set<std::string> subscriptions;
        std::deque<std::string> events;
    };
    std::mutex m_mutex;
    std::unordered_map<std::string, Client> m_clients;
};

StreamEventHub g_streamEvents;

void unsubscribeHostSessionSubscriptions(const std::string& sessionId)
{
    for (const auto& subscriptionId : g_streamEvents.removeSession(sessionId)) {
        asio::post(g_hostCleanupPool, [subscriptionId] {
            g_hostBridge.invoke("market.unsubscribe_ticks",
                json::object{{"subscription_id", subscriptionId}}, std::chrono::seconds(2));
        });
    }
}

json::object makeError(std::string code, std::string message)
{
    return {{"code", std::move(code)}, {"message", std::move(message)}};
}

json::object capabilities()
{
    json::array methods{"system.ping", "system.capabilities",
                        "indicator.register_script", "indicator.compile_script",
                        "indicator.execute_script", "indicator.remove_script"};
    for (const auto& method : g_hostBridge.hostCapabilities()) methods.emplace_back(method);
    json::object featureSet{
        {"pine_script_compile", true}, {"pine_script_execute", true},
        {"pine_script_registration", true},
        {"desktop_host_connected", g_hostBridge.online()},
        {"chart_rendering", g_hostBridge.supports("chart.create")},
        {"drawings", g_hostBridge.supports("drawing.create")},
        {"built_in_indicators", g_hostBridge.supports("indicator.add")},
        {"broker_data_sources", g_hostBridge.supports("datasource.list")},
        {"live_market_streams", g_hostBridge.supports("market.subscribe_ticks")}};
    json::object result{
        {"api_version", "1.0"},
        {"transports", json::array{"http", "websocket"}},
        {"http", json::object{{"health", "/health"}, {"capabilities", "/api/v1/capabilities"},
                               {"rpc", "/api/v1/rpc"}}},
        {"websocket", "/api/v1/stream"},
        {"methods", std::move(methods)},
        {"features", std::move(featureSet)},
        {"limits", json::object{{"max_script_source_bytes", kMaxPineSourceBytes},
                                 {"max_bars_per_execution", kMaxPineBars},
                                 {"max_registered_scripts", kMaxRegisteredScripts},
                                 {"max_loop_iterations", 1000}, {"max_call_depth", 64}}},
        {"unavailable_features", json::object{
            {"charts_and_drawings", "desktop_host_bridge_required"},
            {"built_in_indicators", "desktop_indicator_registry_required"},
            {"historical_market_data", "historical_data_provider_not_available"}}},
    };
    return result;
}

std::optional<std::string_view> unavailableFeature(std::string_view method)
{
    if (method.starts_with("chart.") || method.starts_with("drawing."))
        return "desktop_host_bridge_required";
    if (method.starts_with("data.") || method.starts_with("datasource.") || method.starts_with("market."))
        return "data_source_host_required";
    if (method.starts_with("indicator.") && method != "indicator.compile_script" &&
        method != "indicator.execute_script" && method != "indicator.register_script" &&
        method != "indicator.remove_script")
        return "desktop_indicator_registry_required";
    return std::nullopt;
}

json::value pineValueToJson(const pine::Value& value, unsigned depth = 0)
{
    if (depth > 8 || value.isNa()) return nullptr;
    if (value.isBool()) return value.asBool();
    if (value.isNumber()) {
        const double number = value.asNumber();
        return std::isfinite(number) ? json::value(number) : json::value(nullptr);
    }
    if (value.isString() || value.isColor()) return json::value(value.asString());
    if (value.isArray()) {
        json::array result;
        const auto& items = value.items();
        const auto count = std::min<std::size_t>(items.size(), 1000);
        result.reserve(count);
        for (std::size_t i = 0; i < count; ++i) result.emplace_back(pineValueToJson(items[i], depth + 1));
        return result;
    }
    if (value.isObject()) {
        json::object result;
        for (const auto& [name, field] : value.asObject()->fields)
            result[name] = pineValueToJson(field, depth + 1);
        return result;
    }
    return nullptr;
}

json::array diagnosticsToJson(const pine::DiagnosticBag& diagnostics)
{
    json::array result;
    for (const auto& item : diagnostics.all()) {
        result.emplace_back(json::object{{"severity", pine::severityName(item.severity)},
                                         {"message", item.message}, {"line", item.loc.line},
                                         {"column", item.loc.column}, {"filename", item.filename}});
    }
    return result;
}

const json::value* findMember(const json::object& object, std::string_view key)
{
    const auto found = object.find(key);
    return found == object.end() ? nullptr : &found->value();
}

std::optional<double> jsonNumber(const json::value* value)
{
    if (!value || !value->is_number()) return std::nullopt;
    const double result = value->to_number<double>();
    if (!std::isfinite(result)) return std::nullopt;
    return result;
}

json::object compilePine(const json::object& params)
{
    const auto* sourceValue = findMember(params, "source");
    if (!sourceValue || !sourceValue->is_string())
        return {{"error", makeError("invalid_params", "'source' must be a string.")}};
    const auto source = sourceValue->as_string();
    if (source.size() > kMaxPineSourceBytes)
        return {{"error", makeError("limit_exceeded", "Pine source exceeds the 256 KiB limit.")}};

    pine::Compiler compiler;
    auto compiled = compiler.compile(source, "<api-script>");
    return {{"result", json::object{{"ok", compiled.ok()}, {"version", compiled.version},
                                    {"diagnostics", diagnosticsToJson(compiled.diagnostics)}}}};
}

json::object registerPineScript(const json::object& params)
{
    const auto* nameValue = findMember(params, "name");
    const auto* sourceValue = findMember(params, "source");
    if (!nameValue || !nameValue->is_string() || nameValue->as_string().empty() ||
        !sourceValue || !sourceValue->is_string())
        return {{"error", makeError("invalid_params", "Non-empty 'name' and string 'source' are required.")}};
    if (nameValue->as_string().size() > 128 || sourceValue->as_string().size() > kMaxPineSourceBytes)
        return {{"error", makeError("limit_exceeded", "Name exceeds 128 bytes or source exceeds 256 KiB.")}};

    pine::Compiler compiler;
    auto compiled = compiler.compile(sourceValue->as_string(), "<registered-api-script>");
    if (!compiled.ok())
        return {{"error", makeError("compile_failed", "Pine script did not compile.")},
                {"diagnostics", diagnosticsToJson(compiled.diagnostics)}};

    std::lock_guard lock(g_scriptsMutex);
    if (g_scripts.size() >= kMaxRegisteredScripts)
        return {{"error", makeError("limit_exceeded", "At most 128 scripts may be registered at once.")}};
    const std::string scriptId = "script-" + std::to_string(g_nextScriptId.fetch_add(1, std::memory_order_relaxed));
    g_scripts.emplace(scriptId, std::pair{std::string(nameValue->as_string()), std::string(sourceValue->as_string())});
    return {{"result", json::object{{"script_id", scriptId}, {"name", nameValue->as_string()},
                                    {"version", compiled.version}}}};
}

json::object removePineScript(const json::object& params)
{
    const auto* idValue = findMember(params, "script_id");
    if (!idValue || !idValue->is_string())
        return {{"error", makeError("invalid_params", "'script_id' must be a string.")}};
    std::lock_guard lock(g_scriptsMutex);
    if (g_scripts.erase(std::string(idValue->as_string())) == 0)
        return {{"error", makeError("not_found", "No registered script has that ID.")}};
    return {{"result", json::object{{"removed", true}}}};
}

json::object executePine(const json::object& params)
{
    const auto* sourceValue = findMember(params, "source");
    const auto* barsValue = findMember(params, "bars");
    const auto* scriptIdValue = findMember(params, "script_id");
    std::string registeredSource;
    std::string_view source;
    if (sourceValue && sourceValue->is_string()) {
        source = sourceValue->as_string();
    } else if (scriptIdValue && scriptIdValue->is_string()) {
        std::lock_guard lock(g_scriptsMutex);
        const auto script = g_scripts.find(std::string(scriptIdValue->as_string()));
        if (script == g_scripts.end())
            return {{"error", makeError("not_found", "No registered script has that ID.")}};
        registeredSource = script->second.second;
        source = registeredSource;
    } else {
        return {{"error", makeError("invalid_params", "'source' or registered 'script_id' is required.")}};
    }
    if (!barsValue || !barsValue->is_array())
        return {{"error", makeError("invalid_params", "'bars' array is required.")}};
    if (source.size() > kMaxPineSourceBytes)
        return {{"error", makeError("limit_exceeded", "Pine source exceeds the 256 KiB limit.")}};
    const auto& inputBars = barsValue->as_array();
    if (inputBars.empty() || inputBars.size() > kMaxPineBars)
        return {{"error", makeError("limit_exceeded", "'bars' must contain between 1 and 2000 entries.")}};

    std::vector<pine::Bar> bars;
    bars.reserve(inputBars.size());
    for (std::size_t i = 0; i < inputBars.size(); ++i) {
        if (!inputBars[i].is_object())
            return {{"error", makeError("invalid_bar", "Each bar must be an object.")}};
        const auto& bar = inputBars[i].as_object();
        const auto time = jsonNumber(findMember(bar, "time"));
        const auto open = jsonNumber(findMember(bar, "open"));
        const auto high = jsonNumber(findMember(bar, "high"));
        const auto low = jsonNumber(findMember(bar, "low"));
        const auto close = jsonNumber(findMember(bar, "close"));
        const auto volume = jsonNumber(findMember(bar, "volume"));
        if (!time || !open || !high || !low || !close || !volume || *volume < 0.0 ||
            *high < std::max(*open, *close) || *low > std::min(*open, *close) ||
            std::trunc(*time) != *time || *time < -1.0e15 || *time > 1.0e15)
            return {{"error", makeError("invalid_bar", "Bars require finite time/open/high/low/close/volume values and valid OHLC bounds.")}};
        bars.push_back({*open, *high, *low, *close, *volume, static_cast<std::int64_t>(*time)});
    }

    pine::Compiler compiler;
    auto compiled = compiler.compile(source, "<api-script>");
    if (!compiled.ok())
        return {{"error", makeError("compile_failed", "Pine script did not compile.")},
                {"diagnostics", diagnosticsToJson(compiled.diagnostics)}};

    pine::EngineOptions options;
    options.maxLoopIterations = 1000;
    options.maxCallDepth = 64;
    if (const auto* symbol = findMember(params, "symbol"); symbol && symbol->is_string())
        options.symbol = std::string(symbol->as_string());
    if (const auto* timeframe = findMember(params, "timeframe"); timeframe && timeframe->is_string())
        options.timeframe = std::string(timeframe->as_string());
    pine::Engine engine(std::move(compiled.program), std::move(options));
    try {
        engine.run(bars);
    } catch (const std::exception&) {
        return {{"error", makeError("execution_failed", "Pine script execution failed.")},
                {"diagnostics", diagnosticsToJson(engine.diagnostics())}};
    }
    if (engine.hasErrors())
        return {{"error", makeError("execution_failed", "Pine script execution failed.")},
                {"diagnostics", diagnosticsToJson(engine.diagnostics())}};

    json::array plots;
    const auto& records = engine.plots();
    const auto plotCount = std::min<std::size_t>(records.size(), 20'000);
    plots.reserve(plotCount);
    for (std::size_t i = 0; i < plotCount; ++i) {
        const auto& plot = records[i];
        plots.emplace_back(json::object{{"bar_index", plot.barIndex}, {"kind", plot.kind},
                                        {"title", plot.title}, {"value", pineValueToJson(plot.value)},
                                        {"color", pineValueToJson(plot.color)}, {"style", plot.style},
                                        {"linewidth", plot.linewidth}});
    }
    json::array alerts;
    const auto alertCount = std::min<std::size_t>(engine.alerts().size(), 2000);
    alerts.reserve(alertCount);
    for (std::size_t i = 0; i < alertCount; ++i) {
        const auto& alert = engine.alerts()[i];
        alerts.emplace_back(json::object{{"bar_index", alert.barIndex}, {"message", alert.message},
                                         {"frequency", alert.frequency}});
    }
    return {{"result", json::object{{"bars_processed", bars.size()}, {"plots", std::move(plots)},
                                    {"alerts", std::move(alerts)},
                                    {"truncated", records.size() > plotCount}}}};
}

json::object dispatch(const json::value& input, bool websocketRequest = false)
{
    json::value id = nullptr;
    if (!input.is_object()) {
        return {{"id", id}, {"error", makeError("invalid_request", "Request must be a JSON object.")}};
    }
    const auto& request = input.as_object();
    if (const auto foundId = request.find("id"); foundId != request.end()) id = foundId->value();

    const auto methodIt = request.find("method");
    if (methodIt == request.end() || !methodIt->value().is_string()) {
        return {{"id", id}, {"error", makeError("invalid_request", "Field 'method' must be a string.")}};
    }

    const std::string method(methodIt->value().as_string());
    if (method == "market.subscribe_ticks" && !websocketRequest)
        return {{"id", id}, {"error", makeError("websocket_required", "Tick subscriptions deliver events over the WebSocket stream.")}};
    const auto versionIt = request.find("version");
    if (versionIt != request.end() &&
        (!versionIt->value().is_string() || versionIt->value().as_string() != "1")) {
        return {{"id", id}, {"error", makeError("unsupported_version", "Request version must be '1'.")}};
    }

    if (method == "system.ping") return {{"id", id}, {"result", json::object{{"status", "ok"}}}};
    if (method == "system.capabilities") return {{"id", id}, {"result", capabilities()}};
    const auto paramsIt = request.find("params");
    if (method == "indicator.register_script" || method == "indicator.remove_script" ||
        method == "indicator.compile_script" || method == "indicator.execute_script") {
        if (paramsIt == request.end() || !paramsIt->value().is_object())
            return {{"id", id}, {"error", makeError("invalid_params", "'params' must be an object.")}};
        json::object operation;
        if (method == "indicator.register_script") operation = registerPineScript(paramsIt->value().as_object());
        else if (method == "indicator.remove_script") operation = removePineScript(paramsIt->value().as_object());
        else if (method == "indicator.compile_script") operation = compilePine(paramsIt->value().as_object());
        else operation = executePine(paramsIt->value().as_object());
        if (const auto errorIt = operation.find("error"); errorIt != operation.end()) {
            json::object response{{"id", id}, {"error", errorIt->value()}};
            if (const auto* diagnostics = operation.if_contains("diagnostics"))
                response["diagnostics"] = *diagnostics;
            return response;
        }
        return {{"id", id}, {"result", operation.at("result")}};
    }
    if (const auto reason = unavailableFeature(method)) {
        (void)reason;
        const json::object emptyParams;
        const auto params = paramsIt != request.end() && paramsIt->value().is_object()
            ? paramsIt->value().as_object() : emptyParams;
        const auto operation = g_hostBridge.invoke(method, params);
        if (const auto* error = operation.if_contains("error")) return {{"id", id}, {"error", *error}};
        if (const auto* result = operation.if_contains("result")) return {{"id", id}, {"result", *result}};
        return {{"id", id}, {"error", makeError("invalid_host_response", "Host returned an empty response.")}};
    }
    return {{"id", id}, {"error", makeError("method_not_found", "No such API method: " + method)}};
}

template<class Body, class Allocator>
http::response<http::string_body> responseFor(const http::request<Body, http::basic_fields<Allocator>>& request,
                                               http::status status, std::string body,
                                               std::string_view contentType = "application/json")
{
    http::response<http::string_body> response{status, request.version()};
    response.set(http::field::server, "VenomCandleEngineAPI/1");
    response.set(http::field::content_type, contentType);
    response.keep_alive(request.keep_alive());
    response.body() = std::move(body);
    response.prepare_payload();
    return response;
}

class WebSocketSession : public std::enable_shared_from_this<WebSocketSession> {
public:
    explicit WebSocketSession(beast::tcp_stream&& stream)
        : m_stream(std::move(stream)), m_eventTimer(m_stream.get_executor()) {}

    void accept(http::request<http::string_body> request)
    {
        m_sessionId = "session-" + std::to_string(g_nextSessionId.fetch_add(1, std::memory_order_relaxed));
        m_stream.read_message_max(kMaxRequestBytes);
        m_stream.set_option(websocket::stream_base::timeout::suggested(beast::role_type::server));
        m_stream.set_option(websocket::stream_base::decorator([](websocket::response_type& response) {
            response.set(http::field::server, "VenomCandleEngineAPI/1");
        }));
        m_stream.async_accept(request,
            beast::bind_front_handler(&WebSocketSession::onAccept, shared_from_this()));
    }

private:
    void onAccept(beast::error_code error)
    {
        if (error) return;
        g_streamEvents.addSession(m_sessionId);
        m_sessionRegistered = true;
        m_outgoing.emplace_back(json::serialize(json::object{
            {"event", "connection.ready"}, {"api_version", "1.0"}, {"session_id", m_sessionId}}));
        write();
        read();
        pollEvents();
    }

    void read()
    {
        m_stream.async_read(m_buffer,
            beast::bind_front_handler(&WebSocketSession::onRead, shared_from_this()));
    }

    void onRead(beast::error_code error, std::size_t)
    {
        if (error == websocket::error::closed) { cleanupSession(); return; }
        if (error) { cleanupSession(); return; }
        if (m_stream.got_text()) {
            if (m_outgoing.size() >= kMaxQueuedMessages) {
                m_closeWhenDrained = true;
                m_buffer.consume(m_buffer.size());
                if (!m_writing) close();
                return;
            }
            const auto data = beast::buffers_to_string(m_buffer.data());
            try {
                const auto request = json::parse(data);
                auto response = dispatch(request, true);
                updateStreamSubscription(request, response);
                m_outgoing.emplace_back(json::serialize(response));
            } catch (const std::exception&) {
                m_outgoing.emplace_back(json::serialize(json::object{
                    {"id", nullptr}, {"error", makeError("invalid_json", "Message is not valid JSON.")}}));
            }
            if (!m_writing) write();
        }
        m_buffer.consume(m_buffer.size());
        read();
    }

    void write()
    {
        if (m_outgoing.empty()) return;
        m_writing = true;
        m_stream.text(true);
        m_stream.async_write(asio::buffer(m_outgoing.front()),
            beast::bind_front_handler(&WebSocketSession::onWrite, shared_from_this()));
    }

    void onWrite(beast::error_code error, std::size_t)
    {
        if (error) { cleanupSession(); return; }
        m_outgoing.pop_front();
        if (m_outgoing.empty()) {
            m_writing = false;
            if (m_closeWhenDrained) close();
            return;
        }
        write();
    }

    void pollEvents()
    {
        m_eventTimer.expires_after(std::chrono::milliseconds(40));
        m_eventTimer.async_wait(beast::bind_front_handler(&WebSocketSession::onEventTimer, shared_from_this()));
    }

    void onEventTimer(beast::error_code error)
    {
        if (error || !m_sessionRegistered) return;
        g_streamEvents.publishHostEvents();
        for (auto& event : g_streamEvents.takeEvents(m_sessionId)) {
            if (m_outgoing.size() >= kMaxQueuedMessages) break;
            m_outgoing.emplace_back(std::move(event));
        }
        if (!m_writing) write();
        pollEvents();
    }

    void updateStreamSubscription(const json::value& request, const json::object& response)
    {
        if (!request.is_object()) return;
        const auto method = request.as_object().if_contains("method");
        const auto paramsValue = request.as_object().if_contains("params");
        if (!method || !method->is_string() || !paramsValue || !paramsValue->is_object()) return;
        const auto& params = paramsValue->as_object();
        if (method->as_string() == "market.subscribe_ticks") {
            const auto* resultValue = response.if_contains("result");
            if (!resultValue || !resultValue->is_object()) return;
            const auto* subscription = resultValue->as_object().if_contains("subscription_id");
            if (subscription && subscription->is_string())
                g_streamEvents.subscribe(m_sessionId, std::string(subscription->as_string()));
        } else if (method->as_string() == "market.unsubscribe_ticks") {
            const auto* subscription = params.if_contains("subscription_id");
            const auto* resultValue = response.if_contains("result");
            if (subscription && subscription->is_string() && resultValue && resultValue->is_object()) {
                const auto* unsubscribed = resultValue->as_object().if_contains("unsubscribed");
                if (unsubscribed && unsubscribed->is_bool() && unsubscribed->as_bool())
                    g_streamEvents.unsubscribe(m_sessionId, std::string(subscription->as_string()));
            }
        }
    }

    void cleanupSession()
    {
        if (!m_sessionRegistered) return;
        m_sessionRegistered = false;
        m_eventTimer.cancel();
        unsubscribeHostSessionSubscriptions(m_sessionId);
    }

    void close()
    {
        m_stream.async_close(websocket::close_code::policy_error,
            beast::bind_front_handler(&WebSocketSession::onClose, shared_from_this()));
    }

    void onClose(beast::error_code) { cleanupSession(); }

    websocket::stream<beast::tcp_stream> m_stream;
    asio::steady_timer m_eventTimer;
    beast::flat_buffer m_buffer;
    std::deque<std::string> m_outgoing;
    std::string m_sessionId;
    bool m_writing = false;
    bool m_closeWhenDrained = false;
    bool m_sessionRegistered = false;
};

class HttpSession : public std::enable_shared_from_this<HttpSession> {
public:
    explicit HttpSession(tcp::socket&& socket) : m_stream(std::move(socket)) {}
    void run() { read(); }

private:
    void read()
    {
        m_parser.emplace();
        m_parser->body_limit(kMaxRequestBytes);
        http::async_read(m_stream, m_buffer, *m_parser,
            beast::bind_front_handler(&HttpSession::onRead, shared_from_this()));
    }

    void onRead(beast::error_code error, std::size_t)
    {
        if (error == http::error::end_of_stream) return close();
        if (error) return;
        auto request = m_parser->release();
        if (websocket::is_upgrade(request) && request.target() == kStreamPath) {
            std::make_shared<WebSocketSession>(std::move(m_stream))->accept(std::move(request));
            return;
        }
        auto response = handle(request);
        const bool keepAlive = response.keep_alive();
        auto sharedResponse = std::make_shared<http::response<http::string_body>>(std::move(response));
        http::async_write(m_stream, *sharedResponse,
            [self = shared_from_this(), sharedResponse, keepAlive](beast::error_code writeError, std::size_t) {
                if (writeError) return;
                if (keepAlive) self->read();
                else self->close();
            });
    }

    template<class Body, class Fields>
    http::response<http::string_body> handle(const http::request<Body, Fields>& request)
    {
        const std::string target(request.target());
        if (request.method() == http::verb::get && target == "/health") {
            return responseFor(request, http::status::ok,
                json::serialize(json::object{{"status", "ok"}, {"api_version", "1.0"}}));
        }
        if (request.method() == http::verb::get && target == kCapabilitiesPath) {
            return responseFor(request, http::status::ok, json::serialize(capabilities()));
        }
        if (request.method() == http::verb::post && target == kRpcPath) {
            try {
                return responseFor(request, http::status::ok,
                    json::serialize(dispatch(json::parse(request.body()))));
            } catch (const std::exception&) {
                return responseFor(request, http::status::bad_request, json::serialize(json::object{
                    {"id", nullptr}, {"error", makeError("invalid_json", "Request body is not valid JSON.")}}));
            }
        }
        if (target.starts_with(kApiPrefix)) {
            return responseFor(request, http::status::not_found, json::serialize(json::object{
                {"error", makeError("not_found", "No such API route.")}}));
        }
        return responseFor(request, http::status::not_found, json::serialize(json::object{
            {"error", makeError("not_found", "No such route.")}}));
    }

    void close()
    {
        beast::error_code ignored;
        m_stream.socket().shutdown(tcp::socket::shutdown_send, ignored);
    }

    beast::tcp_stream m_stream;
    beast::flat_buffer m_buffer;
    std::optional<http::request_parser<http::string_body>> m_parser;
};

class Listener : public std::enable_shared_from_this<Listener> {
public:
    Listener(asio::io_context& context, tcp::endpoint endpoint)
        : m_context(context), m_acceptor(asio::make_strand(context))
    {
        beast::error_code error;
        m_acceptor.open(endpoint.protocol(), error);
        if (error) throw beast::system_error(error);
        m_acceptor.set_option(asio::socket_base::reuse_address(true), error);
        if (error) throw beast::system_error(error);
        m_acceptor.bind(endpoint, error);
        if (error) throw beast::system_error(error);
        m_acceptor.listen(asio::socket_base::max_listen_connections, error);
        if (error) throw beast::system_error(error);
    }

    void run() { accept(); }
    void close() noexcept
    {
        beast::error_code ignored;
        m_acceptor.close(ignored);
    }

private:
    void accept()
    {
        m_acceptor.async_accept(asio::make_strand(m_context),
            beast::bind_front_handler(&Listener::onAccept, shared_from_this()));
    }
    void onAccept(beast::error_code error, tcp::socket socket)
    {
        if (!error) std::make_shared<HttpSession>(std::move(socket))->run();
        if (m_acceptor.is_open()) accept();
    }

    asio::io_context& m_context;
    tcp::acceptor m_acceptor;
};
} // namespace

struct ApiServer::Impl {
    explicit Impl(ServerConfig serverConfig)
        : config(serverConfig), context(std::max(1, serverConfig.workerThreads))
    {
        listener = std::make_shared<Listener>(context, tcp::endpoint(asio::ip::make_address("127.0.0.1"), config.port));
    }
    ServerConfig config;
    asio::io_context context;
    std::shared_ptr<Listener> listener;
    std::atomic<bool> stopping{false};
};

ApiServer::ApiServer(ServerConfig config) : m_impl(std::make_unique<Impl>(config)) {}
ApiServer::~ApiServer() { stop(); }

int ApiServer::run()
{
    g_hostBridge.start();
    m_impl->listener->run();
    std::cout << "VenomCandle Engine API listening on http://127.0.0.1:" << m_impl->config.port << '\n';
    std::vector<std::thread> workers;
    workers.reserve(static_cast<std::size_t>(std::max(1, m_impl->config.workerThreads)));
    for (int i = 0; i < std::max(1, m_impl->config.workerThreads); ++i)
        workers.emplace_back([this] { m_impl->context.run(); });
    for (auto& worker : workers) worker.join();
    return 0;
}

void ApiServer::stop() noexcept
{
    if (!m_impl || m_impl->stopping.exchange(true)) return;
    g_hostBridge.stop();
    m_impl->listener->close();
    m_impl->context.stop();
}

} // namespace vc::engine_api
