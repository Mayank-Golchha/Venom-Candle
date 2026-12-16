// Generic, broker-neutral HTTP/REST transport.
//
// Owns no broker endpoint knowledge and parses no broker payload. It performs
// HTTP requests (GET/POST/PUT/DELETE/PATCH), supports TLS, arbitrary headers,
// authentication headers supplied by the caller, request timeouts, response
// headers, cancellation and bounded asynchronous execution.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace vc::brokers::common {

class RestClient {
public:
    enum class Method { Get, Post, Put, Delete, Patch };

    using CancelPredicate = std::function<bool()>;
    struct Response;
    using AsyncCallback = std::function<void(Response)>;

    struct Header {
        std::string name;
        std::string value;
    };

    struct Request {
        Method method = Method::Get;
        // Absolute URL or path relative to Options::baseUrl.
        std::string pathOrUrl;
        std::string body;
        std::vector<Header> headers;
        // 0 -> Options::timeoutSeconds.
        long timeoutSeconds = 0;
        bool followRedirects = true;
    };

    struct Response {
        long status = 0; // HTTP status; 0 on transport error
        std::string body;
        std::vector<Header> headers;
        std::string error; // transport error; empty on HTTP response
        bool cancelled = false;
        [[nodiscard]] bool ok() const noexcept { return error.empty() && status >= 200 && status < 300; }
    };

    struct Options {
        std::string baseUrl;
        std::vector<Header> defaultHeaders;
        long timeoutSeconds = 30;
        bool followRedirects = true;
        bool verifyPeer = true;
        std::string caPath; // empty -> system defaults
        std::string userAgent;
        std::size_t maxAsyncQueue = 256;
    };

    RestClient() = default;
    explicit RestClient(Options options);
    ~RestClient(); // shutdown()

    RestClient(const RestClient&) = delete;
    RestClient& operator=(const RestClient&) = delete;

    void setOptions(Options options);
    [[nodiscard]] Options options() const;
    void setBaseUrl(std::string baseUrl);
    void setDefaultHeaders(std::vector<Header> headers);
    void setTimeoutSeconds(long seconds) noexcept;

    // Blocking request. Safe to call from multiple threads: each thread reuses
    // its own libcurl easy handle and connection cache.
    [[nodiscard]] Response execute(const Request& request,
                                   CancelPredicate cancelled = {}) const;
    [[nodiscard]] Response get(std::string_view pathOrUrl,
                               CancelPredicate cancelled = {}) const;
    [[nodiscard]] Response postJson(std::string_view pathOrUrl,
                                    std::string_view jsonBody,
                                    CancelPredicate cancelled = {}) const;
    [[nodiscard]] Response putJson(std::string_view pathOrUrl,
                                   std::string_view jsonBody,
                                   CancelPredicate cancelled = {}) const;
    [[nodiscard]] Response deleteRequest(std::string_view pathOrUrl,
                                         CancelPredicate cancelled = {}) const;

    // Bounded asynchronous execution. The callback runs on the REST worker
    // thread. Returns false when the queue is full or the client is shut down.
    bool enqueue(Request request, AsyncCallback callback,
                 CancelPredicate cancelled = {});
    void shutdown() noexcept;
    [[nodiscard]] bool asyncRunning() const noexcept { return m_workerRunning.load(); }

private:
    struct AsyncJob {
        Request request;
        AsyncCallback callback;
        CancelPredicate cancelled;
    };

    void ensureWorker();
    void workerLoop();

    mutable std::mutex m_optionsMutex;
    Options m_options;

    std::atomic<bool> m_workerRunning{false};
    std::atomic<bool> m_workerStop{false};
    std::thread m_worker;
    mutable std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::deque<AsyncJob> m_queue;
};

} // namespace vc::brokers::common
