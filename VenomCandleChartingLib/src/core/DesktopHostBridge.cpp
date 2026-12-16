#include "core/DesktopHostBridge.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string_view>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace vc {
namespace json = boost::json;
namespace {
constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\VenomCandle.EngineHost.v1";
constexpr std::uint32_t kMaxFrameBytes = 1024 * 1024;
#if defined(_WIN32)
bool readExact(HANDLE pipe, void* data, DWORD bytes)
{
    auto* cursor = static_cast<unsigned char*>(data);
    DWORD remaining = bytes;
    while (remaining != 0) {
        OVERLAPPED operation{};
        operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!operation.hEvent) return false;
        DWORD read = 0;
        BOOL completed = ReadFile(pipe, cursor, remaining, &read, &operation);
        if (!completed && GetLastError() == ERROR_IO_PENDING)
            completed = GetOverlappedResult(pipe, &operation, &read, TRUE);
        CloseHandle(operation.hEvent);
        if (!completed || read == 0) return false;
        cursor += read;
        remaining -= read;
    }
    return true;
}

bool writeExact(HANDLE pipe, const void* data, DWORD bytes)
{
    auto* cursor = static_cast<const unsigned char*>(data);
    DWORD remaining = bytes;
    while (remaining != 0) {
        OVERLAPPED operation{};
        operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!operation.hEvent) return false;
        DWORD written = 0;
        BOOL completed = WriteFile(pipe, cursor, remaining, &written, &operation);
        if (!completed && GetLastError() == ERROR_IO_PENDING)
            completed = GetOverlappedResult(pipe, &operation, &written, TRUE);
        CloseHandle(operation.hEvent);
        if (!completed || written == 0) return false;
        cursor += written;
        remaining -= written;
    }
    return true;
}

bool readFrame(HANDLE pipe, std::string& output)
{
    std::uint32_t length = 0;
    if (!readExact(pipe, &length, sizeof(length)) || length == 0 || length > kMaxFrameBytes) return false;
    output.resize(length);
    return readExact(pipe, output.data(), length);
}

bool writeFrame(HANDLE pipe, std::string_view message)
{
    if (message.empty() || message.size() > kMaxFrameBytes) return false;
    const auto length = static_cast<std::uint32_t>(message.size());
    return writeExact(pipe, &length, sizeof(length)) &&
           writeExact(pipe, message.data(), static_cast<DWORD>(message.size()));
}
#endif
}

DesktopHostBridge::DesktopHostBridge() = default;
DesktopHostBridge::~DesktopHostBridge() { stop(); }

void DesktopHostBridge::start()
{
#if defined(_WIN32)
    if (!m_worker.joinable()) {
        m_stopping.store(false, std::memory_order_release);
        m_worker = std::thread([this] { workerLoop(); });
        m_writer = std::thread([this] { writerLoop(); });
    }
#endif
}

void DesktopHostBridge::stop() noexcept
{
    m_stopping.store(true, std::memory_order_release);
#if defined(_WIN32)
    {
        std::lock_guard lock(m_pipeMutex);
        HANDLE pipe = static_cast<HANDLE>(m_pipe);
        if (pipe != INVALID_HANDLE_VALUE) CancelIoEx(pipe, nullptr);
    }
#endif
    m_replyCv.notify_all();
    if (m_worker.joinable()) m_worker.join();
    if (m_writer.joinable()) m_writer.join();
    std::lock_guard lock(m_pipeMutex);
#if defined(_WIN32)
    HANDLE pipe = static_cast<HANDLE>(m_pipe);
    if (pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe);
        m_pipe = INVALID_HANDLE_VALUE;
    }
#endif
}

std::vector<DesktopHostBridge::Command> DesktopHostBridge::takeCommands()
{
    std::vector<Command> output;
    std::lock_guard lock(m_queueMutex);
    output.reserve(m_commands.size());
    while (!m_commands.empty()) {
        output.push_back(std::move(m_commands.front()));
        m_commands.pop_front();
    }
    return output;
}

void DesktopHostBridge::respond(std::string correlationId, json::object response)
{
    response["protocol"] = "venomcandle.engine-host";
    response["version"] = 1;
    response["kind"] = "response";
    response["correlation_id"] = std::move(correlationId);
    std::lock_guard lock(m_queueMutex);
    if (m_replies.size() < 256) m_replies.push_back(std::move(response));
    m_replyCv.notify_one();
}

void DesktopHostBridge::emitEvent(std::string name, json::object payload)
{
    std::lock_guard lock(m_queueMutex);
    if (m_replies.size() >= 256) {
        const auto oldestEvent = std::find_if(m_replies.begin(), m_replies.end(), [](const auto& queued) {
            const auto* kind = queued.if_contains("kind");
            return kind && kind->is_string() && kind->as_string() == "event";
        });
        if (oldestEvent != m_replies.end()) m_replies.erase(oldestEvent);
        else return;
    }
    m_replies.emplace_back(json::object{{"protocol", "venomcandle.engine-host"}, {"version", 1},
        {"kind", "event"}, {"event_id", m_nextHostEvent++},
        {"event", std::move(name)}, {"payload", std::move(payload)}});
    m_replyCv.notify_one();
}

bool DesktopHostBridge::connectPipe()
{
#if defined(_WIN32)
    while (!m_stopping.load(std::memory_order_acquire)) {
        HANDLE pipe = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) {
            DWORD mode = PIPE_READMODE_BYTE;
            SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
            {
                std::lock_guard lock(m_pipeMutex);
                m_pipe = pipe;
            }
            return true;
        }
        const DWORD lastError = GetLastError();
        if (lastError == ERROR_PIPE_BUSY) WaitNamedPipeW(kPipeName, 500);
        else std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
#endif
    return false;
}

bool DesktopHostBridge::writeMessage(const json::object& message)
{
#if defined(_WIN32)
    const std::string serialized = json::serialize(message);
    std::lock_guard lock(m_pipeMutex);
    HANDLE pipe = static_cast<HANDLE>(m_pipe);
    if (pipe == INVALID_HANDLE_VALUE) return false;
    return writeFrame(pipe, serialized);
#else
    (void)message;
    return false;
#endif
}

void DesktopHostBridge::writerLoop()
{
#if defined(_WIN32)
    while (!m_stopping.load(std::memory_order_acquire)) {
        json::object reply;
        {
            std::unique_lock lock(m_queueMutex);
            m_replyCv.wait_for(lock, std::chrono::milliseconds(100), [this] {
                return m_stopping.load(std::memory_order_acquire) || !m_replies.empty();
            });
            if (m_stopping.load(std::memory_order_acquire)) break;
            if (m_replies.empty()) continue;
            reply = std::move(m_replies.front());
            m_replies.pop_front();
        }
        if (!writeMessage(reply)) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
#endif
}

void DesktopHostBridge::workerLoop()
{
#if defined(_WIN32)
    constexpr std::string_view hostCaps[] = {
        "chart.create", "chart.close", "chart.list", "chart.get_state",
        "chart.set_symbol", "chart.set_timeframe", "chart.set_type",
        "chart.show_drawing_toolbar", "chart.hide_drawing_toolbar",
        "drawing.create", "drawing.list", "drawing.find", "drawing.delete",
        "chart.show_menu_bar", "chart.hide_menu_bar",
        "datasource.list", "datasource.use_demo",
        "market.subscribe_ticks", "market.unsubscribe_ticks"
    };
    while (connectPipe()) {
        json::array capabilities;
        for (auto cap : hostCaps) capabilities.emplace_back(cap);
        if (!writeMessage({{"protocol", "venomcandle.engine-host"}, {"version", 1},
                           {"kind", "register"}, {"instance_id", "desktop"},
                           {"pid", static_cast<std::int64_t>(GetCurrentProcessId())},
                           {"app_version", "0.1.0"}, {"capabilities", std::move(capabilities)}}))
            break;
        std::string frame;
        if (!readFrame(static_cast<HANDLE>(m_pipe), frame)) break;
        try {
            const auto registered = json::parse(frame).as_object();
            const auto kind = registered.if_contains("kind");
            if (!kind || !kind->is_string() || kind->as_string() != "registered") break;
        } catch (...) { break; }

        while (!m_stopping.load(std::memory_order_acquire)) {
            if (!readFrame(static_cast<HANDLE>(m_pipe), frame)) break;
            try {
                const auto message = json::parse(frame).as_object();
                const auto kind = message.if_contains("kind");
                const auto correlation = message.if_contains("correlation_id");
                const auto command = message.if_contains("command");
                const auto payload = message.if_contains("payload");
                if (!kind || !kind->is_string() || kind->as_string() != "command" ||
                    !correlation || !correlation->is_string() || !command || !command->is_string() ||
                    !payload || !payload->is_object()) continue;
                std::lock_guard lock(m_queueMutex);
                if (m_commands.size() >= 256) {
                    m_replies.emplace_back(json::object{
                        {"protocol", "venomcandle.engine-host"}, {"version", 1}, {"kind", "response"},
                        {"error", json::object{{"code", "host_busy"}, {"message", "Desktop command queue is full."}}},
                        {"correlation_id", correlation->as_string()}});
                    m_replyCv.notify_one();
                    continue;
                }
                m_commands.push_back({std::string(correlation->as_string()),
                    std::string(command->as_string()), payload->as_object()});
            } catch (...) {}

        }
        {
            std::lock_guard lock(m_pipeMutex);
            HANDLE pipe = static_cast<HANDLE>(m_pipe);
            m_pipe = INVALID_HANDLE_VALUE;
            if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
#endif
}

} // namespace vc
