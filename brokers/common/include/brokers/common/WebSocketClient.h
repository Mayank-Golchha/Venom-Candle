// Generic, broker-neutral WebSocket transport.
//
// This class knows nothing about any broker's wire format. It connects, keeps
// the socket alive, reconnects with backoff, sends text/binary frames and hands
// raw frames to the owning broker adapter. Protocol decoding (JSON, Protobuf,
// vendor binary layouts) always lives in the broker-specific decoder.
//
// One instance represents one connection. Every broker owns its own instance
// and configuration while sharing this implementation.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace vc::brokers::common {

enum class ConnectionState : std::uint8_t {
    Disconnected = 0,
    Connecting = 1,
    Connected = 2,
    Reconnecting = 3,
    Closing = 4,
};

[[nodiscard]] const char* connectionStateName(ConnectionState state) noexcept;

class WebSocketClient {
public:
    struct Callbacks {
        std::function<void()> onOpen;
        // The span/string view is valid only for the duration of the callback.
        std::function<void(std::span<const std::byte>)> onBinary;
        std::function<void(std::string_view)> onText;
        // Transport-level, non-fatal. Never contains credentials.
        std::function<void(std::string_view)> onError;
        // One connection attempt ended (after close or failure).
        std::function<void()> onClose;
        std::function<void(ConnectionState)> onState;
    };

    struct Options {
        std::string url;
        std::vector<std::pair<std::string, std::string>> headers;

        // Heartbeat is optional. When heartbeatSeconds > 0 the client sends
        // heartbeatMessage periodically and replies with heartbeatReply when
        // the peer sends the heartbeat message. Both are plain text frames.
        int heartbeatSeconds = 0;
        std::string heartbeatMessage = "ping";
        std::string heartbeatReply = "pong";

        int connectTimeoutSeconds = 15;
        int reconnectInitialMs = 1000;
        int reconnectMaxMs = 30000;
        int reconnectJitterMs = 250;
        bool tlsVerifyPeer = true;
        std::string tlsCaPath; // empty -> system defaults
        std::size_t maxFrameBytes = 4u * 1024u * 1024u;

        // Produces text payloads to send after every successful (re)connect.
        // It is read fresh on each connect so cancelled subscriptions are never
        // revived by a reconnect.
        std::function<std::vector<std::string>()> resubscribe;
    };

    WebSocketClient() = default;
    ~WebSocketClient(); // stop()

    WebSocketClient(const WebSocketClient&) = delete;
    WebSocketClient& operator=(const WebSocketClient&) = delete;

    void setCallbacks(Callbacks callbacks);
    void setOptions(Options options);

    // Starts the transport thread. Returns false when already running.
    bool start();
    // Graceful, idempotent shutdown. No callback is invoked after it returns.
    void stop() noexcept;

    [[nodiscard]] bool running() const noexcept { return m_running.load(); }
    [[nodiscard]] ConnectionState state() const noexcept { return m_state.load(); }

    // Thread-safe send. `send` is the historical text-only name.
    void send(std::string message) { sendText(std::move(message)); }
    void sendText(std::string message);
    void sendBinary(std::span<const std::byte> message);
    void sendBinary(std::vector<std::byte> message);

private:
    struct SessionBase;
    struct TlsSession;
    struct PlainSession;
    using Session = std::shared_ptr<SessionBase>;

    struct Outgoing {
        std::string payload;
        bool binary = false;
    };

    void run();
    void startConnect(const Session& session);
    void onConnected(const Session& session);
    void scheduleRead(const Session& session);
    void scheduleHeartbeat(const Session& session);
    void pumpOutgoing(const Session& session);
    void flushStaged(const Session& session);
    void deliver(const std::byte* data, std::size_t size, bool binary);
    void setState(ConnectionState state) noexcept;
    void reportError(std::string_view message) noexcept;
    [[nodiscard]] std::vector<std::string> currentResubscribePayloads() const;

    Callbacks m_callbacks;
    Options m_options;

    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_running{false};
    std::atomic<ConnectionState> m_state{ConnectionState::Disconnected};
    std::thread m_thread;

    mutable std::mutex m_sendMutex;
    std::deque<Outgoing> m_outgoing; // staged until the io thread collects it
    std::condition_variable m_sendCv;

    Session m_session; // guarded by m_sendMutex
};

} // namespace vc::brokers::common
