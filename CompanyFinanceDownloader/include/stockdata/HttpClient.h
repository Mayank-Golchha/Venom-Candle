#pragma once

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "stockdata/DataCache.h"
#include "stockdata/DataStatus.h"

namespace stockdata {

/// Cancellation flag shared between a caller and in-flight work.
using CancelToken = std::shared_ptr<std::atomic<bool>>;

inline CancelToken makeCancelToken() { return std::make_shared<std::atomic<bool>>(false); }
inline bool isCancelled(const CancelToken& token) { return token && token->load(std::memory_order_relaxed); }

struct HttpClientOptions {
    std::string userAgent =
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
        "Chrome/143.0.0.0 Safari/537.36";
    std::string defaultReferer;
    int connectTimeoutMs = 5000;
    int requestTimeoutMs = 20000;
    int maxRetries = 3;            ///< retries after the first attempt
    int baseBackoffMs = 400;       ///< exponential backoff base
    int maxBackoffMs = 8000;
    int maxRetryAfterSeconds = 30; ///< upper bound for Retry-After sleeps
    int maxConcurrentRequests = 4; ///< global cap on simultaneous transport calls
    double minRequestIntervalMs = 250.0; ///< pacing between request starts per client
    long defaultCacheTtlSeconds = 0;     ///< 0 disables caching
    bool enableCache = false;
};

struct HttpRequest {
    std::string url;
    std::string accept = "application/json, text/plain, */*";
    std::string referer;  ///< empty -> HttpClientOptions::defaultReferer
    std::map<std::string, std::string> headers;
    bool useCache = true;
    long cacheTtlSeconds = -1;  ///< -1 -> options.defaultCacheTtlSeconds; 0 -> do not cache
    std::string dedupeKey;      ///< empty -> url
};

struct HttpResponse {
    long statusCode = 0;
    long curlCode = 0;
    bool transportOk = false;
    std::string body;
    std::string contentType;
    std::string effectiveUrl;
    std::string error;
    std::map<std::string, std::string> headers;  ///< lower-case header names
    int attempts = 0;
    bool rateLimited = false;
    bool accessRestricted = false;
    bool notFound = false;
    bool timedOut = false;
    bool cancelled = false;
    bool fromCache = false;
    long cacheAgeSeconds = 0;

    bool httpOk() const { return transportOk && statusCode >= 200 && statusCode < 300; }
    std::string header(const std::string& lowerCaseName) const {
        auto it = headers.find(lowerCaseName);
        return it == headers.end() ? std::string() : it->second;
    }
};

/// One HTTP round-trip without retries. Production uses libcurl; tests inject a fake.
class IHttpTransport {
public:
    virtual ~IHttpTransport() = default;
    virtual HttpResponse perform(const HttpRequest& request, const CancelToken& cancel) = 0;
};

/// libcurl transport. One easy handle per call, so it is safe for concurrent use after
/// curl_global_init (performed once by HttpClient's constructor path).
class CurlHttpTransport : public IHttpTransport {
public:
    explicit CurlHttpTransport(HttpClientOptions options);
    HttpResponse perform(const HttpRequest& request, const CancelToken& cancel) override;

private:
    HttpClientOptions options_;
};

/// HTTP client with bounded retries, exponential backoff + full jitter, Retry-After handling,
/// per-client pacing, a global concurrency cap, in-flight GET deduplication and optional caching.
class HttpClient {
public:
    explicit HttpClient(HttpClientOptions options = {}, std::shared_ptr<IHttpTransport> transport = nullptr,
                        std::shared_ptr<ICache> cache = nullptr);
    ~HttpClient();

    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    const HttpClientOptions& options() const { return options_; }
    HttpClientOptions& options() { return options_; }
    void setTransport(std::shared_ptr<IHttpTransport> transport);
    void setCache(std::shared_ptr<ICache> cache);

    /// Executes a request with the full resilience policy. Never throws for network/HTTP errors.
    HttpResponse execute(const HttpRequest& request, const CancelToken& cancel = nullptr);

    /// Aggregate counters (thread-safe, for diagnostics/tests).
    struct Counters {
        long long transportCalls = 0;
        long long cacheHits = 0;
        long long retries = 0;
        long long dedupWaits = 0;
    };
    Counters counters() const;
    void resetCounters();

    static bool isRetryableStatus(long statusCode);
    static long parseRetryAfterMs(const std::string& value, long maxSeconds);

private:
    struct InFlight {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        HttpResponse result;
    };

    HttpResponse executeTransportWithRetries(const HttpRequest& request, const CancelToken& cancel);
    void pace(const CancelToken& cancel);
    bool sleepInterruptible(long long milliseconds, const CancelToken& cancel);

    HttpClientOptions options_;
    std::shared_ptr<IHttpTransport> transport_;
    std::shared_ptr<ICache> cache_;
    std::shared_ptr<ICache> ownedMemoryCache_;

    std::mutex paceMutex_;
    std::atomic<long long> nextSlotMs_{0};

    struct Semaphore;
    std::unique_ptr<Semaphore> semaphore_;

    std::mutex inflightMutex_;
    std::map<std::string, std::shared_ptr<InFlight>> inflight_;

    mutable std::mutex countersMutex_;
    Counters counters_;
};

}  // namespace stockdata
