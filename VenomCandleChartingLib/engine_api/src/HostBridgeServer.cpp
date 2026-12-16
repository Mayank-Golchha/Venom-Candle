#include "engine_api/HostBridgeServer.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace vc::engine_api {
namespace json = boost::json;
namespace {
constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\VenomCandle.EngineHost.v1";
constexpr std::uint32_t kMaxFrameBytes = 1024 * 1024;
std::atomic<std::uint64_t> g_requestId{1};

json::object error(std::string code, std::string message)
{
    return {{"code", std::move(code)}, {"message", std::move(message)}};
}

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

struct HostBridgeServer::Impl {
    mutable std::mutex stateMutex;
    std::mutex writeMutex;
    std::mutex launchMutex;
    std::unordered_map<std::string, std::shared_ptr<std::promise<json::object>>> pending;
    std::deque<json::object> events;
    std::vector<std::string> capabilities;
    std::string hostId;
    std::atomic<bool> stopping{false};
    std::atomic<bool> connected{false};
    std::thread worker;
#if defined(_WIN32)
    HANDLE pipe = INVALID_HANDLE_VALUE;
#endif

    void failPending(std::string code, std::string message)
    {
        std::unordered_map<std::string, std::shared_ptr<std::promise<json::object>>> waiting;
        {
            std::lock_guard lock(stateMutex);
            waiting.swap(pending);
            capabilities.clear();
            hostId.clear();
            events.clear();
            connected.store(false, std::memory_order_release);
        }
        for (auto& [id, promise] : waiting) {
            (void)id;
            try { promise->set_value({{"error", error(code, message)}}); } catch (...) {}
        }
    }

#if defined(_WIN32)
    bool launchDesktopHost(std::string& failure)
    {
        std::lock_guard launchLock(launchMutex);
        if (connected.load(std::memory_order_acquire)) return true;

        std::wstring serverPath(32768, L'\0');
        const DWORD pathLength = GetModuleFileNameW(nullptr, serverPath.data(),
                                                   static_cast<DWORD>(serverPath.size()));
        if (pathLength == 0 || pathLength >= serverPath.size()) {
            failure = "Could not determine the Engine API server executable directory.";
            return false;
        }
        serverPath.resize(pathLength);
        const auto hostPath = std::filesystem::path(serverPath).parent_path() / L"VenomCandle.exe";
        if (!std::filesystem::exists(hostPath)) {
            failure = "VenomCandle.exe was not found next to the server. Build the API-enabled desktop target.";
            return false;
        }

        std::wstring commandLine = L"\"" + hostPath.wstring() + L"\" --engine-host";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(hostPath.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0,
                            nullptr, hostPath.parent_path().c_str(), &startup, &process)) {
            failure = "Could not launch the standalone VenomCandle chart host (Windows error " +
                      std::to_string(GetLastError()) + ").";
            return false;
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);

        for (int attempt = 0; attempt < 300; ++attempt) {
            if (connected.load(std::memory_order_acquire)) return true;
            Sleep(100);
        }
        failure = "The chart host was launched but did not register within 30 seconds. Check its window or log for startup errors.";
        return false;
    }

    bool send(const json::object& message)
    {
        const std::string serialized = json::serialize(message);
        std::lock_guard writeLock(writeMutex);
        std::lock_guard stateLock(stateMutex);
        if (pipe == INVALID_HANDLE_VALUE) return false;
        return writeFrame(pipe, serialized);
    }

    void run()
    {
        while (!stopping.load(std::memory_order_acquire)) {
            HANDLE nextPipe = CreateNamedPipeW(kPipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
                kMaxFrameBytes, kMaxFrameBytes, 0, nullptr);
            if (nextPipe == INVALID_HANDLE_VALUE) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
            {
                std::lock_guard lock(stateMutex);
                pipe = nextPipe;
            }
            OVERLAPPED connectOperation{};
            connectOperation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            BOOL connectedToClient = FALSE;
            if (connectOperation.hEvent) {
                connectedToClient = ConnectNamedPipe(nextPipe, &connectOperation);
                if (!connectedToClient) {
                    const DWORD errorCode = GetLastError();
                    if (errorCode == ERROR_PIPE_CONNECTED) connectedToClient = TRUE;
                    else if (errorCode == ERROR_IO_PENDING) {
                        DWORD connectedBytes = 0;
                        connectedToClient = GetOverlappedResult(nextPipe, &connectOperation,
                                                                &connectedBytes, TRUE);
                    }
                }
                CloseHandle(connectOperation.hEvent);
            }
            if (!connectedToClient || stopping.load(std::memory_order_acquire)) {
                DisconnectNamedPipe(nextPipe);
                CloseHandle(nextPipe);
                std::lock_guard lock(stateMutex);
                if (pipe == nextPipe) pipe = INVALID_HANDLE_VALUE;
                continue;
            }

            std::string frame;
            try {
                if (!readFrame(nextPipe, frame)) throw std::runtime_error("host disconnected before registration");
                const auto registration = json::parse(frame).as_object();
                const auto kind = registration.if_contains("kind");
                const auto version = registration.if_contains("version");
                const auto supported = registration.if_contains("capabilities");
                if (!kind || !kind->is_string() || kind->as_string() != "register" ||
                    !version || !version->is_int64() || version->as_int64() != 1 ||
                    !supported || !supported->is_array())
                    throw std::runtime_error("invalid host registration");
                std::vector<std::string> hostCapabilities;
                for (const auto& item : supported->as_array())
                    if (item.is_string()) hostCapabilities.emplace_back(item.as_string());
                const auto pid = registration.if_contains("pid");
                const std::string assignedHost = "desktop-" +
                    std::to_string(pid && pid->is_int64() ? pid->as_int64() : 0);
                {
                    std::lock_guard lock(stateMutex);
                    hostId = assignedHost;
                    capabilities = std::move(hostCapabilities);
                    connected.store(true, std::memory_order_release);
                }
                if (!writeFrame(nextPipe, json::serialize(json::object{
                        {"protocol", "venomcandle.engine-host"}, {"version", 1},
                        {"kind", "registered"}, {"host_id", assignedHost}})))
                    throw std::runtime_error("failed to acknowledge host registration");

                while (!stopping.load(std::memory_order_acquire) && readFrame(nextPipe, frame)) {
                    const auto message = json::parse(frame).as_object();
                    const auto messageKind = message.if_contains("kind");
                    if (!messageKind || !messageKind->is_string()) continue;
                    if (messageKind->as_string() == "event") {
                        const auto eventName = message.if_contains("event");
                        const auto payload = message.if_contains("payload");
                        if (!eventName || !eventName->is_string() || !payload || !payload->is_object()) continue;
                        std::lock_guard lock(stateMutex);
                        if (events.size() >= 4096) events.pop_front();
                        events.push_back(json::object{{"event", eventName->as_string()},
                            {"payload", payload->as_object()}});
                        continue;
                    }
                    if (messageKind->as_string() != "response") continue;
                    const auto correlation = message.if_contains("correlation_id");
                    if (!correlation || !correlation->is_string()) continue;
                    std::shared_ptr<std::promise<json::object>> promise;
                    {
                        std::lock_guard lock(stateMutex);
                        auto found = pending.find(std::string(correlation->as_string()));
                        if (found == pending.end()) continue;
                        promise = std::move(found->second);
                        pending.erase(found);
                    }
                    try {
                        if (const auto* result = message.if_contains("result"))
                            promise->set_value({{"result", *result}});
                        else if (const auto* hostError = message.if_contains("error"))
                            promise->set_value({{"error", *hostError}});
                        else promise->set_value({{"error", error("invalid_host_response", "Host response has no result or error.")}});
                    } catch (...) {}
                }
            } catch (...) {
                // A malformed or disconnected host is removed; desktop operation continues.
            }
            failPending("host_disconnected", "Desktop host disconnected before replying.");
            DisconnectNamedPipe(nextPipe);
            CloseHandle(nextPipe);
            {
                std::lock_guard lock(stateMutex);
                if (pipe == nextPipe) pipe = INVALID_HANDLE_VALUE;
            }
        }
    }
#endif
};

HostBridgeServer::HostBridgeServer() : m_impl(std::make_unique<Impl>()) {}
HostBridgeServer::~HostBridgeServer() { stop(); }

void HostBridgeServer::start()
{
#if defined(_WIN32)
    if (!m_impl->worker.joinable()) {
        m_impl->stopping.store(false, std::memory_order_release);
        m_impl->worker = std::thread([impl = m_impl.get()] { impl->run(); });
    }
#endif
}

void HostBridgeServer::stop() noexcept
{
    if (!m_impl) return;
    m_impl->stopping.store(true, std::memory_order_release);
#if defined(_WIN32)
    {
        std::lock_guard lock(m_impl->stateMutex);
        if (m_impl->pipe != INVALID_HANDLE_VALUE) CancelIoEx(m_impl->pipe, nullptr);
    }
#endif
    if (m_impl->worker.joinable()) m_impl->worker.join();
    m_impl->failPending("server_stopping", "Engine API server is stopping.");
}

bool HostBridgeServer::online() const noexcept
{
    return m_impl->connected.load(std::memory_order_acquire);
}

bool HostBridgeServer::supports(std::string_view command) const
{
    std::lock_guard lock(m_impl->stateMutex);
    return std::find(m_impl->capabilities.begin(), m_impl->capabilities.end(), command) != m_impl->capabilities.end();
}

std::vector<std::string> HostBridgeServer::hostCapabilities() const
{
    std::lock_guard lock(m_impl->stateMutex);
    return m_impl->capabilities;
}

std::vector<json::object> HostBridgeServer::takeEvents()
{
    std::lock_guard lock(m_impl->stateMutex);
    std::vector<json::object> result;
    result.reserve(m_impl->events.size());
    while (!m_impl->events.empty()) {
        result.push_back(std::move(m_impl->events.front()));
        m_impl->events.pop_front();
    }
    return result;
}

json::object HostBridgeServer::invoke(std::string_view command, const json::object& payload,
                                     std::chrono::milliseconds timeout)
{
#if defined(_WIN32)
    if (!online() && command == "chart.create") {
        std::string launchFailure;
        if (!m_impl->launchDesktopHost(launchFailure))
            return {{"error", error("host_launch_failed", std::move(launchFailure))}};
    }
    if (!online()) return {{"error", error("host_unavailable", "No VenomCandle desktop host is connected.")}};
    if (!supports(command)) return {{"error", error("host_capability_unavailable", "Connected desktop host does not support this command.")}};
    const std::string correlation = "host-" + std::to_string(g_requestId.fetch_add(1, std::memory_order_relaxed));
    auto promise = std::make_shared<std::promise<json::object>>();
    auto future = promise->get_future();
    {
        std::lock_guard lock(m_impl->stateMutex);
        if (!m_impl->connected.load(std::memory_order_acquire))
            return {{"error", error("host_unavailable", "Desktop host disconnected.")}};
        m_impl->pending.emplace(correlation, promise);
    }
    if (!m_impl->send({{"protocol", "venomcandle.engine-host"}, {"version", 1},
                       {"kind", "command"}, {"host_id", m_impl->hostId},
                       {"correlation_id", correlation}, {"command", command}, {"payload", payload}})) {
        std::lock_guard lock(m_impl->stateMutex);
        m_impl->pending.erase(correlation);
        return {{"error", error("host_disconnected", "Could not send command to desktop host.")}};
    }
    if (future.wait_for(timeout) != std::future_status::ready) {
        std::lock_guard lock(m_impl->stateMutex);
        m_impl->pending.erase(correlation);
        return {{"error", error("host_timeout", "Desktop host did not complete the command before the deadline.")}};
    }
    return future.get();
#else
    (void)command; (void)payload; (void)timeout;
    return {{"error", error("host_unavailable", "Desktop Host Bridge is currently supported on Windows only.")}};
#endif
}

} // namespace vc::engine_api
