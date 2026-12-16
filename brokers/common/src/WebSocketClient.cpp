#include "brokers/common/WebSocketClient.h"
#include "brokers/common/DefaultCaBundle.h"

#include <algorithm>
#include <chrono>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>

#include <openssl/err.h>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

namespace vc::brokers::common {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace websocket = beast::websocket;
namespace ssl = asio::ssl;
using tcp = asio::ip::tcp;

namespace {

struct ParsedUrl {
    std::string scheme = "wss";
    std::string host;
    std::string port = "443";
    std::string target = "/";
};

ParsedUrl parseWsUrl(std::string_view url) {
    ParsedUrl out;
    std::string_view rest = url;
    const std::size_t schemePos = rest.find("://");
    if (schemePos != std::string_view::npos) {
        out.scheme = std::string(rest.substr(0, schemePos));
        rest.remove_prefix(schemePos + 3);
    }
    const std::size_t slash = rest.find('/');
    std::string_view authority = slash == std::string_view::npos ? rest : rest.substr(0, slash);
    out.target = slash == std::string_view::npos ? "/" : std::string(rest.substr(slash));
    if (const std::size_t at = authority.find('@'); at != std::string_view::npos)
        authority.remove_prefix(at + 1);
    if (const std::size_t colon = authority.rfind(':'); colon != std::string_view::npos) {
        out.host = std::string(authority.substr(0, colon));
        out.port = std::string(authority.substr(colon + 1));
    } else {
        out.host = std::string(authority);
        out.port = (out.scheme == "ws") ? "80" : "443";
    }
    return out;
}

bool isTlsScheme(std::string_view scheme) {
    return scheme == "wss" || scheme == "https";
}

} // namespace

const char* connectionStateName(ConnectionState state) noexcept {
    switch (state) {
    case ConnectionState::Disconnected: return "disconnected";
    case ConnectionState::Connecting: return "connecting";
    case ConnectionState::Connected: return "connected";
    case ConnectionState::Reconnecting: return "reconnecting";
    case ConnectionState::Closing: return "closing";
    }
    return "unknown";
}

// ---------------------------------------------------------------------------
// One connection attempt. Derived sessions own the TLS/plain WebSocket stream.
// ---------------------------------------------------------------------------

struct WebSocketClient::SessionBase {
    explicit SessionBase(WebSocketClient* owner) : owner(owner) {}
    virtual ~SessionBase() = default;

    virtual void asyncConnect(const ParsedUrl& url,
                              std::function<void(beast::error_code)> done) = 0;
    virtual void asyncHandshake(const ParsedUrl& url,
                                std::function<void(beast::error_code)> done) = 0;
    virtual void asyncRead(std::function<void(beast::error_code, std::size_t, bool)> done) = 0;
    virtual void asyncWrite(std::string& payload, bool binary,
                            std::function<void(beast::error_code, std::size_t)> done) = 0;
    virtual void setNoDelay() noexcept = 0;
    virtual void cancelPending() noexcept = 0;
    virtual void close() noexcept = 0;

    WebSocketClient* owner = nullptr;
    asio::io_context io;
    asio::steady_timer heartbeat{io};
    asio::steady_timer connectTimer{io};
    beast::flat_buffer readBuffer;
    std::deque<Outgoing> outgoing;
    std::string writingMsg;
    bool writing = false;
    bool reading = false;
    bool connected = false;
};

struct WebSocketClient::TlsSession final : SessionBase {
    explicit TlsSession(WebSocketClient* owner) : SessionBase(owner) {}
    ssl::context ctx{ssl::context::tls_client};
    std::unique_ptr<websocket::stream<beast::ssl_stream<beast::tcp_stream>>> ws;
    std::unique_ptr<tcp::resolver> resolver;

    void asyncConnect(const ParsedUrl& url,
                      std::function<void(beast::error_code)> done) override {
        resolver = std::make_unique<tcp::resolver>(io);
        resolver->async_resolve(url.host, url.port,
            [this, done = std::move(done)](beast::error_code ec, tcp::resolver::results_type results) {
                if (ec) { done(ec); return; }
                beast::get_lowest_layer(*ws).async_connect(results,
                    [done = std::move(done)](beast::error_code connectEc, const tcp::endpoint&) {
                        done(connectEc);
                    });
            });
    }

    void asyncHandshake(const ParsedUrl& url,
                        std::function<void(beast::error_code)> done) override {
        if (!SSL_set_tlsext_host_name(ws->next_layer().native_handle(), url.host.c_str())) {
            done(beast::error_code(static_cast<int>(::ERR_get_error()),
                                   asio::error::get_ssl_category()));
            return;
        }
        ws->next_layer().async_handshake(ssl::stream_base::client,
            [this, url, done = std::move(done)](beast::error_code ec) {
                if (ec) { done(ec); return; }
                ws->set_option(websocket::stream_base::timeout::suggested(beast::role_type::client));
                ws->set_option(websocket::stream_base::decorator(
                    [this](websocket::request_type& request) {
                        if (!owner) return;
                        for (const auto& [name, value] : owner->m_options.headers)
                            request.set(name, value);
                    }));
                ws->async_handshake(url.host, url.target, std::move(done));
            });
    }

    void asyncRead(std::function<void(beast::error_code, std::size_t, bool)> done) override {
        ws->async_read(readBuffer,
            [this, done = std::move(done)](beast::error_code ec, std::size_t size) {
                done(ec, size, ws->got_binary());
            });
    }

    void asyncWrite(std::string& payload, bool binary,
                    std::function<void(beast::error_code, std::size_t)> done) override {
        ws->binary(binary);
        ws->async_write(asio::buffer(payload), std::move(done));
    }

    void setNoDelay() noexcept override {
        beast::error_code ignored;
        if (ws) beast::get_lowest_layer(*ws).socket().set_option(tcp::no_delay(true), ignored);
    }

    void cancelPending() noexcept override {
        if (resolver) resolver->cancel();
        if (ws) {
            beast::error_code ignored;
            auto& socket = beast::get_lowest_layer(*ws).socket();
            socket.cancel(ignored);
            socket.close(ignored);
        }
    }

    void close() noexcept override {
        beast::error_code ignored;
        if (ws) beast::get_lowest_layer(*ws).socket().close(ignored);
    }
};

struct WebSocketClient::PlainSession final : SessionBase {
    explicit PlainSession(WebSocketClient* owner) : SessionBase(owner) {}
    std::unique_ptr<websocket::stream<beast::tcp_stream>> ws;
    std::unique_ptr<tcp::resolver> resolver;

    void asyncConnect(const ParsedUrl& url,
                      std::function<void(beast::error_code)> done) override {
        resolver = std::make_unique<tcp::resolver>(io);
        resolver->async_resolve(url.host, url.port,
            [this, done = std::move(done)](beast::error_code ec, tcp::resolver::results_type results) {
                if (ec) { done(ec); return; }
                ws->next_layer().async_connect(results,
                    [done = std::move(done)](beast::error_code connectEc, const tcp::endpoint&) {
                        done(connectEc);
                    });
            });
    }

    void asyncHandshake(const ParsedUrl& url,
                        std::function<void(beast::error_code)> done) override {
        ws->set_option(websocket::stream_base::timeout::suggested(beast::role_type::client));
        ws->set_option(websocket::stream_base::decorator(
            [this](websocket::request_type& request) {
                if (!owner) return;
                for (const auto& [name, value] : owner->m_options.headers)
                    request.set(name, value);
            }));
        ws->async_handshake(url.host, url.target, std::move(done));
    }

    void asyncRead(std::function<void(beast::error_code, std::size_t, bool)> done) override {
        ws->async_read(readBuffer,
            [this, done = std::move(done)](beast::error_code ec, std::size_t size) {
                done(ec, size, ws->got_binary());
            });
    }

    void asyncWrite(std::string& payload, bool binary,
                    std::function<void(beast::error_code, std::size_t)> done) override {
        ws->binary(binary);
        ws->async_write(asio::buffer(payload), std::move(done));
    }

    void setNoDelay() noexcept override {
        beast::error_code ignored;
        if (ws) ws->next_layer().socket().set_option(tcp::no_delay(true), ignored);
    }

    void cancelPending() noexcept override {
        if (resolver) resolver->cancel();
        if (ws) {
            beast::error_code ignored;
            auto& socket = ws->next_layer().socket();
            socket.cancel(ignored);
            socket.close(ignored);
        }
    }

    void close() noexcept override {
        beast::error_code ignored;
        if (ws) ws->next_layer().socket().close(ignored);
    }
};

// ---------------------------------------------------------------------------

WebSocketClient::~WebSocketClient() { stop(); }

void WebSocketClient::setCallbacks(Callbacks callbacks) { m_callbacks = std::move(callbacks); }
void WebSocketClient::setOptions(Options options) { m_options = std::move(options); }

void WebSocketClient::setState(ConnectionState state) noexcept {
    m_state.store(state);
    if (!m_callbacks.onState) return;
    try { m_callbacks.onState(state); } catch (...) {}
}

void WebSocketClient::reportError(std::string_view message) noexcept {
    if (!m_callbacks.onError) return;
    try { m_callbacks.onError(message); } catch (...) {}
}

bool WebSocketClient::start() {
    bool expected = false;
    if (!m_running.compare_exchange_strong(expected, true)) return false;
    m_stop.store(false);
    m_thread = std::thread([this] { run(); });
    return true;
}

void WebSocketClient::stop() noexcept {
    if (m_stop.exchange(true)) {
        // Another caller is already stopping; wait for the transport thread.
        if (m_thread.joinable() && m_thread.get_id() != std::this_thread::get_id()) m_thread.join();
        return;
    }
    setState(ConnectionState::Closing);
    { std::lock_guard lock(m_sendMutex); m_outgoing.clear(); }
    m_sendCv.notify_all();
    Session session;
    { std::lock_guard lock(m_sendMutex); session = m_session; }
    if (session) {
        try {
            asio::post(session->io, [session] {
                session->heartbeat.cancel();
                session->connectTimer.cancel();
                session->cancelPending();
            });
        } catch (...) {
            session->io.stop();
        }
    }
    if (m_thread.joinable()) {
        if (m_thread.get_id() == std::this_thread::get_id()) m_thread.detach();
        else m_thread.join();
    }
    { std::lock_guard lock(m_sendMutex); m_session.reset(); }
    m_running.store(false);
    m_state.store(ConnectionState::Disconnected);
}

void WebSocketClient::sendText(std::string message) {
    if (m_stop.load()) return;
    Session session;
    {
        std::lock_guard lock(m_sendMutex);
        m_outgoing.push_back({std::move(message), false});
        session = m_session;
    }
    m_sendCv.notify_all();
    if (session) {
        try { asio::post(session->io, [this, session] { flushStaged(session); }); } catch (...) {}
    }
}

void WebSocketClient::sendBinary(std::span<const std::byte> message) {
    if (m_stop.load()) return;
    std::string payload(reinterpret_cast<const char*>(message.data()), message.size());
    Session session;
    {
        std::lock_guard lock(m_sendMutex);
        m_outgoing.push_back({std::move(payload), true});
        session = m_session;
    }
    m_sendCv.notify_all();
    if (session) {
        try { asio::post(session->io, [this, session] { flushStaged(session); }); } catch (...) {}
    }
}

void WebSocketClient::sendBinary(std::vector<std::byte> message) {
    sendBinary(std::span<const std::byte>(message.data(), message.size()));
}

std::vector<std::string> WebSocketClient::currentResubscribePayloads() const {
    if (m_options.resubscribe) {
        try { return m_options.resubscribe(); } catch (...) { return {}; }
    }
    return {};
}

void WebSocketClient::deliver(const std::byte* data, std::size_t size, bool binary) {
    if (m_stop.load()) return;
    try {
        if (binary) {
            if (m_callbacks.onBinary)
                m_callbacks.onBinary(std::span<const std::byte>(data, size));
        } else {
            if (m_callbacks.onText)
                m_callbacks.onText(std::string_view(reinterpret_cast<const char*>(data), size));
        }
    } catch (...) {
        reportError("websocket receive callback failed");
    }
}

void WebSocketClient::pumpOutgoing(const Session& session) {
    if (!session || session->writing || session->outgoing.empty()) return;
    session->writing = true;
    session->writingMsg = std::move(session->outgoing.front().payload);
    const bool binary = session->outgoing.front().binary;
    session->outgoing.pop_front();
    session->asyncWrite(session->writingMsg, binary,
        [this, session](beast::error_code ec, std::size_t) {
            session->writing = false;
            if (m_stop.load()) return;
            if (ec) { session->io.stop(); return; }
            pumpOutgoing(session);
        });
}

void WebSocketClient::flushStaged(const Session& session) {
    if (!session) return;
    std::deque<Outgoing> staged;
    { std::lock_guard lock(m_sendMutex); staged.swap(m_outgoing); }
    for (auto& message : staged) session->outgoing.push_back(std::move(message));
    pumpOutgoing(session);
}

void WebSocketClient::scheduleRead(const Session& session) {
    if (!session || m_stop.load() || session->reading) return;
    session->reading = true;
    session->asyncRead(
        [this, session](beast::error_code ec, std::size_t size, bool binary) {
            session->reading = false;
            if (m_stop.load()) return;
            if (ec) { session->io.stop(); return; }

            auto data = session->readBuffer.data();
            const auto* bytes = reinterpret_cast<const std::byte*>(data.data());
            if (!binary) {
                std::string_view text(reinterpret_cast<const char*>(bytes), size);
                if (!m_options.heartbeatReply.empty() && text == m_options.heartbeatReply) {
                    session->readBuffer.consume(size);
                    scheduleRead(session);
                    return;
                }
                if (!m_options.heartbeatMessage.empty() && text == m_options.heartbeatMessage &&
                    !m_options.heartbeatReply.empty()) {
                    session->outgoing.push_back({m_options.heartbeatReply, false});
                    pumpOutgoing(session);
                    session->readBuffer.consume(size);
                    scheduleRead(session);
                    return;
                }
            }
            deliver(bytes, size, binary);
            session->readBuffer.consume(size);
            scheduleRead(session);
        });
}

void WebSocketClient::scheduleHeartbeat(const Session& session) {
    if (!session || m_options.heartbeatSeconds <= 0 || m_options.heartbeatMessage.empty()) return;
    session->heartbeat.expires_after(
        std::chrono::seconds(std::max(1, m_options.heartbeatSeconds)));
    session->heartbeat.async_wait([this, session](beast::error_code ec) {
        if (m_stop.load() || ec) return;
        session->outgoing.push_back({m_options.heartbeatMessage, false});
        pumpOutgoing(session);
        scheduleHeartbeat(session);
    });
}

void WebSocketClient::onConnected(const Session& session) {
    if (m_stop.load()) return;
    session->connected = true;
    session->connectTimer.cancel();
    setState(ConnectionState::Connected);

    if (m_callbacks.onOpen) {
        try { m_callbacks.onOpen(); } catch (...) { reportError("websocket open callback failed"); }
    }

    for (const std::string& payload : currentResubscribePayloads()) {
        if (m_stop.load()) break;
        session->outgoing.push_back({payload, false});
    }

    scheduleRead(session);
    scheduleHeartbeat(session);
    flushStaged(session);
    pumpOutgoing(session);
}

void WebSocketClient::startConnect(const Session& session) {
    ParsedUrl url;
    try {
        url = parseWsUrl(m_options.url);
        if (url.host.empty()) throw std::runtime_error("empty host");
    } catch (const std::exception& ex) {
        reportError(std::string("connect setup: ") + ex.what());
        return;
    }

    session->readBuffer.max_size(m_options.maxFrameBytes);
    session->connectTimer.expires_after(
        std::chrono::seconds(std::max(1, m_options.connectTimeoutSeconds)));
    session->connectTimer.async_wait([this, session](beast::error_code ec) {
        if (ec || m_stop.load()) return;
        reportError("websocket connect timeout");
        session->close();
        session->io.stop();
    });

    session->asyncConnect(url, [this, session, url](beast::error_code connectEc) {
        if (m_stop.load()) return;
        if (connectEc) {
            reportError(std::string("tcp connect: ") + connectEc.message());
            session->io.stop();
            return;
        }
        session->setNoDelay();
        session->asyncHandshake(url, [this, session](beast::error_code wsEc) {
            if (m_stop.load()) return;
            if (wsEc) {
                reportError(std::string("websocket handshake: ") + wsEc.message());
                session->io.stop();
                return;
            }
            onConnected(session);
        });
    });
}

void WebSocketClient::run() {
    std::mt19937 rng(std::random_device{}());
    int backoffMs = std::max(1, m_options.reconnectInitialMs);
    setState(ConnectionState::Connecting);

    while (!m_stop.load()) {
        ParsedUrl url = parseWsUrl(m_options.url);
        const bool tls = isTlsScheme(url.scheme);

        Session session;
        if (tls) {
            auto tlsSession = std::make_shared<TlsSession>(this);
            tlsSession->ctx.set_verify_mode(m_options.tlsVerifyPeer ? ssl::verify_peer : ssl::verify_none);
            beast::error_code ec;
            const std::filesystem::path caPath = m_options.tlsCaPath.empty()
                ? bundledCaBundlePath() : caBundlePathFromUtf8(m_options.tlsCaPath);
            if (!caPath.empty())
                tlsSession->ctx.load_verify_file(caBundlePathString(caPath), ec);
            else
                tlsSession->ctx.set_default_verify_paths(ec);
            tlsSession->ws = std::make_unique<websocket::stream<beast::ssl_stream<beast::tcp_stream>>>(
                tlsSession->io, tlsSession->ctx);
            session = std::move(tlsSession);
        } else {
            auto plainSession = std::make_shared<PlainSession>(this);
            plainSession->ws = std::make_unique<websocket::stream<beast::tcp_stream>>(plainSession->io);
            session = std::move(plainSession);
        }

        { std::lock_guard lock(m_sendMutex); m_session = session; }

        startConnect(session);
        session->io.run(); // returns on failure, timeout, or stop()

        { std::lock_guard lock(m_sendMutex); if (m_session == session) m_session.reset(); }

        // Skip the blocking TLS/WebSocket close handshake: cancel first, then
        // close the raw socket. Shutdown stays prompt even mid-handshake.
        session->heartbeat.cancel();
        session->connectTimer.cancel();
        session->close();

        if (session->connected) backoffMs = std::max(1, m_options.reconnectInitialMs);
        if (m_callbacks.onClose) {
            try { m_callbacks.onClose(); } catch (...) { reportError("websocket close callback failed"); }
        }
        if (m_stop.load()) break;

        setState(ConnectionState::Reconnecting);
        int sleepMs = backoffMs;
        if (m_options.reconnectJitterMs > 0) {
            std::uniform_int_distribution<int> dist(0, m_options.reconnectJitterMs);
            sleepMs += dist(rng);
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(sleepMs);
        while (!m_stop.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        backoffMs = std::min(backoffMs * 2, std::max(1, m_options.reconnectMaxMs));
    }

    m_running.store(false);
    setState(ConnectionState::Disconnected);
}

} // namespace vc::brokers::common
