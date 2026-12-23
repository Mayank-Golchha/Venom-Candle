#include "stockdata/HttpClient.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>

#include <curl/curl.h>

namespace stockdata {

namespace {

long long steadyNowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string trimCopy(const std::string& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

void ensureCurlGlobalInit() {
    static std::once_flag flag;
    std::call_once(flag, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

std::size_t writeCallback(char* ptr, std::size_t size, std::size_t nmemb, void* userdata) {
    const std::size_t bytes = size * nmemb;
    static_cast<std::string*>(userdata)->append(ptr, bytes);
    return bytes;
}

struct HeaderCapture {
    std::map<std::string, std::string>* headers = nullptr;
};

std::size_t headerCallback(char* buffer, std::size_t size, std::size_t nitems, void* userdata) {
    const std::size_t bytes = size * nitems;
    auto* capture = static_cast<HeaderCapture*>(userdata);
    std::string line(buffer, bytes);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.rfind("HTTP/", 0) == 0) {
        // A new status line (after redirect or 100-continue) starts a fresh header block.
        capture->headers->clear();
        return bytes;
    }
    const auto colon = line.find(':');
    if (colon != std::string::npos) {
        std::string name = toLowerCopy(trimCopy(line.substr(0, colon)));
        std::string value = trimCopy(line.substr(colon + 1));
        if (!name.empty()) (*capture->headers)[name] = value;
    }
    return bytes;
}

int progressCallback(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto* cancel = static_cast<const CancelToken*>(clientp);
    if (cancel && *cancel && (*cancel)->load(std::memory_order_relaxed)) return 1;  // abort transfer
    return 0;
}

}  // namespace

// ---------------------------------------------------------------------------
// CurlHttpTransport
// ---------------------------------------------------------------------------

CurlHttpTransport::CurlHttpTransport(HttpClientOptions options) : options_(std::move(options)) {
    ensureCurlGlobalInit();
}

HttpResponse CurlHttpTransport::perform(const HttpRequest& request, const CancelToken& cancel) {
    HttpResponse response;
    if (isCancelled(cancel)) {
        response.cancelled = true;
        response.error = "cancelled before request";
        return response;
    }
    if (request.url.rfind("http://", 0) != 0 && request.url.rfind("https://", 0) != 0) {
        response.error = "unsupported URL scheme (only http/https)";
        response.curlCode = CURLE_URL_MALFORMAT;
        return response;
    }

    CURL* handle = curl_easy_init();
    if (!handle) {
        response.error = "curl_easy_init failed";
        return response;
    }

    char errorBuffer[CURL_ERROR_SIZE];
    errorBuffer[0] = '\0';

    curl_easy_setopt(handle, CURLOPT_URL, request.url.c_str());
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(std::max(100, options_.connectTimeoutMs)));
    curl_easy_setopt(handle, CURLOPT_TIMEOUT_MS, static_cast<long>(std::max(100, options_.requestTimeoutMs)));
    curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(handle, CURLOPT_USERAGENT, options_.userAgent.c_str());
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &response.body);
    curl_easy_setopt(handle, CURLOPT_ERRORBUFFER, errorBuffer);
    curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, progressCallback);
    curl_easy_setopt(handle, CURLOPT_XFERINFODATA, &cancel);

    HeaderCapture capture{&response.headers};
    curl_easy_setopt(handle, CURLOPT_HEADERFUNCTION, headerCallback);
    curl_easy_setopt(handle, CURLOPT_HEADERDATA, &capture);

    struct curl_slist* headerList = nullptr;
    auto addHeader = [&headerList](const std::string& name, const std::string& value) {
        if (name.find_first_of("\r\n") != std::string::npos || value.find_first_of("\r\n") != std::string::npos) return;
        const std::string line = name + ": " + value;
        headerList = curl_slist_append(headerList, line.c_str());
    };
    addHeader("Accept", request.accept.empty() ? std::string("*/*") : request.accept);
    const std::string referer = request.referer.empty() ? options_.defaultReferer : request.referer;
    if (!referer.empty()) addHeader("Referer", referer);
    for (const auto& kv : request.headers) addHeader(kv.first, kv.second);
    if (headerList) curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headerList);

    const CURLcode code = curl_easy_perform(handle);
    response.curlCode = static_cast<long>(code);
    if (code == CURLE_OK) {
        long status = 0;
        curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
        response.statusCode = status;
        response.transportOk = true;
        char* effective = nullptr;
        curl_easy_getinfo(handle, CURLINFO_EFFECTIVE_URL, &effective);
        response.effectiveUrl = effective ? effective : request.url;
        auto ct = response.headers.find("content-type");
        if (ct != response.headers.end()) response.contentType = ct->second;
    } else {
        response.transportOk = false;
        if (isCancelled(cancel) || code == CURLE_ABORTED_BY_CALLBACK) {
            response.cancelled = true;
            response.error = "cancelled";
        } else {
            response.timedOut = (code == CURLE_OPERATION_TIMEDOUT);
            std::string detail = errorBuffer[0] ? std::string(errorBuffer) : std::string(curl_easy_strerror(code));
            response.error = std::string("curl(") + std::to_string(static_cast<int>(code)) + "): " + detail;
        }
    }

    if (headerList) curl_slist_free_all(headerList);
    curl_easy_cleanup(handle);
    return response;
}

// ---------------------------------------------------------------------------
// HttpClient
// ---------------------------------------------------------------------------

struct HttpClient::Semaphore {
    std::mutex mutex;
    std::condition_variable cv;
    int available = 1;
    explicit Semaphore(int count) : available(std::max(1, count)) {}

    bool acquire(const CancelToken& cancel) {
        std::unique_lock<std::mutex> lock(mutex);
        while (available <= 0) {
            if (isCancelled(cancel)) return false;
            cv.wait_for(lock, std::chrono::milliseconds(50));
        }
        if (isCancelled(cancel)) return false;
        --available;
        return true;
    }
    void release() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++available;
        }
        cv.notify_one();
    }
};

HttpClient::HttpClient(HttpClientOptions options, std::shared_ptr<IHttpTransport> transport, std::shared_ptr<ICache> cache)
    : options_(std::move(options)),
      transport_(transport ? std::move(transport) : std::make_shared<CurlHttpTransport>(options_)),
      semaphore_(new Semaphore(options_.maxConcurrentRequests)) {
    if (cache) {
        cache_ = std::move(cache);
    } else if (options_.enableCache) {
        ownedMemoryCache_ = std::make_shared<MemoryCache>();
        cache_ = ownedMemoryCache_;
    }
}

HttpClient::~HttpClient() = default;

void HttpClient::setTransport(std::shared_ptr<IHttpTransport> transport) {
    std::lock_guard<std::mutex> lock(inflightMutex_);
    transport_ = transport ? std::move(transport) : std::make_shared<CurlHttpTransport>(options_);
}

void HttpClient::setCache(std::shared_ptr<ICache> cache) {
    std::lock_guard<std::mutex> lock(inflightMutex_);
    cache_ = std::move(cache);
}

HttpClient::Counters HttpClient::counters() const {
    std::lock_guard<std::mutex> lock(countersMutex_);
    return counters_;
}

void HttpClient::resetCounters() {
    std::lock_guard<std::mutex> lock(countersMutex_);
    counters_ = Counters{};
}

bool HttpClient::isRetryableStatus(long statusCode) {
    return statusCode == 408 || statusCode == 425 || statusCode == 429 || (statusCode >= 500 && statusCode <= 599);
}

long HttpClient::parseRetryAfterMs(const std::string& value, long maxSeconds) {
    const std::string text = trimCopy(value);
    if (text.empty()) return -1;
    const long long capMs = static_cast<long long>(std::max<long>(0, maxSeconds)) * 1000;
    bool allDigits = true;
    for (char c : text) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            allDigits = false;
            break;
        }
    }
    if (allDigits) {
        long long seconds = 0;
        try {
            seconds = std::stoll(text);
        } catch (...) {
            return -1;
        }
        return static_cast<long>(std::min(seconds * 1000, capMs));
    }
    // HTTP-date form: "Wed, 21 Oct 2015 07:28:00 GMT"
    std::tm tm{};
    std::istringstream is(text);
    is >> std::get_time(&tm, "%a, %d %b %Y %H:%M:%S");
    if (is.fail()) return -1;
#if defined(_WIN32)
    const std::time_t when = _mkgmtime(&tm);
#else
    const std::time_t when = timegm(&tm);
#endif
    if (when == static_cast<std::time_t>(-1)) return -1;
    const long long now = static_cast<long long>(std::time(nullptr));
    const long long diffMs = (static_cast<long long>(when) - now) * 1000;
    if (diffMs <= 0) return 0;
    return static_cast<long>(std::min(diffMs, capMs));
}

bool HttpClient::sleepInterruptible(long long milliseconds, const CancelToken& cancel) {
    if (milliseconds <= 0) return !isCancelled(cancel);
    const long long deadline = steadyNowMs() + milliseconds;
    while (true) {
        if (isCancelled(cancel)) return false;
        const long long remaining = deadline - steadyNowMs();
        if (remaining <= 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min<long long>(remaining, 25)));
    }
}

void HttpClient::pace(const CancelToken& cancel) {
    const double interval = options_.minRequestIntervalMs;
    if (interval <= 0) return;
    long long waitUntil = 0;
    {
        std::lock_guard<std::mutex> lock(paceMutex_);
        const long long now = steadyNowMs();
        const long long previousSlot = nextSlotMs_.load();
        waitUntil = std::max(now, previousSlot);
        nextSlotMs_.store(waitUntil + static_cast<long long>(std::llround(interval)));
    }
    const long long waitMs = waitUntil - steadyNowMs();
    if (waitMs > 0) sleepInterruptible(waitMs, cancel);
}

HttpResponse HttpClient::executeTransportWithRetries(const HttpRequest& request, const CancelToken& cancel) {
    HttpResponse response;
    const int totalAttempts = std::max(0, options_.maxRetries) + 1;
    for (int attempt = 1; attempt <= totalAttempts; ++attempt) {
        if (isCancelled(cancel)) {
            response.cancelled = true;
            response.error = "cancelled";
            return response;
        }
        pace(cancel);
        if (!semaphore_->acquire(cancel)) {
            response.cancelled = true;
            response.error = "cancelled";
            return response;
        }
        HttpResponse current;
        {
            std::shared_ptr<IHttpTransport> transport;
            {
                std::lock_guard<std::mutex> lock(inflightMutex_);
                transport = transport_;
            }
            {
                std::lock_guard<std::mutex> lock(countersMutex_);
                ++counters_.transportCalls;
            }
            current = transport->perform(request, cancel);
            semaphore_->release();
        }
        current.attempts = attempt;

        if (current.cancelled || isCancelled(cancel)) {
            current.cancelled = true;
            current.error = "cancelled";
            return current;
        }
        if (current.transportOk && current.statusCode >= 200 && current.statusCode < 300) {
            return current;
        }
        if (current.statusCode == 401 || current.statusCode == 403) {
            current.accessRestricted = true;
            if (current.error.empty()) current.error = "HTTP " + std::to_string(current.statusCode);
            return current;
        }
        if (current.statusCode == 404 || current.statusCode == 410) {
            current.notFound = true;
            if (current.error.empty()) current.error = "HTTP " + std::to_string(current.statusCode);
            return current;
        }

        const bool retryable = !current.transportOk || isRetryableStatus(current.statusCode);
        if (!retryable || attempt >= totalAttempts) {
            if (current.statusCode == 429) current.rateLimited = true;
            if (current.error.empty()) {
                current.error = current.transportOk ? "HTTP " + std::to_string(current.statusCode)
                                                    : "transport error";
            }
            return current;
        }

        // Compute the wait. Retry-After wins for 429/503 when present and valid.
        long long delayMs = -1;
        if (current.statusCode == 429 || current.statusCode == 503) {
            const long parsed = parseRetryAfterMs(current.header("retry-after"), options_.maxRetryAfterSeconds);
            if (parsed >= 0) delayMs = parsed;
        }
        if (delayMs < 0) {
            const int exponent = std::min(attempt - 1, 20);
            const long long base = static_cast<long long>(std::max(0, options_.baseBackoffMs)) << exponent;
            const long long capped = std::min<long long>(base, std::max(0, options_.maxBackoffMs));
            thread_local std::mt19937_64 rng(std::random_device{}() ^
                                             static_cast<unsigned long long>(steadyNowMs()));
            std::uniform_int_distribution<long long> jitter(0, std::max<long long>(0, capped));
            delayMs = jitter(rng);
        }
        {
            std::lock_guard<std::mutex> lock(countersMutex_);
            ++counters_.retries;
        }
        if (!sleepInterruptible(delayMs, cancel)) {
            current.cancelled = true;
            current.error = "cancelled";
            return current;
        }
    }
    response.error = "retry loop exhausted";
    return response;
}

HttpResponse HttpClient::execute(const HttpRequest& request, const CancelToken& cancel) {
    HttpResponse response;
    if (isCancelled(cancel)) {
        response.cancelled = true;
        response.error = "cancelled";
        return response;
    }
    if (request.url.empty()) {
        response.error = "empty URL";
        return response;
    }

    long ttl = request.cacheTtlSeconds < 0 ? options_.defaultCacheTtlSeconds : request.cacheTtlSeconds;
    std::shared_ptr<ICache> cache;
    {
        std::lock_guard<std::mutex> lock(inflightMutex_);
        cache = cache_;
    }
    if (!request.useCache || !cache) ttl = 0;

    if (ttl > 0) {
        CachedResponse cached;
        long age = 0;
        if (cache->get(request.url, ttl, cached, age)) {
            response.statusCode = cached.statusCode;
            response.transportOk = true;
            response.body = std::move(cached.body);
            response.contentType = cached.contentType;
            response.effectiveUrl = cached.effectiveUrl.empty() ? request.url : cached.effectiveUrl;
            response.headers = std::move(cached.headers);
            response.fromCache = true;
            response.cacheAgeSeconds = age;
            {
                std::lock_guard<std::mutex> lock(countersMutex_);
                ++counters_.cacheHits;
            }
            return response;
        }
    }

    // In-flight deduplication for identical GET URLs.
    const std::string key = request.dedupeKey.empty() ? request.url : request.dedupeKey;
    std::shared_ptr<InFlight> flight;
    bool leader = false;
    {
        std::lock_guard<std::mutex> lock(inflightMutex_);
        auto it = inflight_.find(key);
        if (it != inflight_.end()) {
            flight = it->second;
        } else {
            flight = std::make_shared<InFlight>();
            inflight_[key] = flight;
            leader = true;
        }
    }

    if (!leader) {
        {
            std::lock_guard<std::mutex> lock(countersMutex_);
            ++counters_.dedupWaits;
        }
        std::unique_lock<std::mutex> lock(flight->mutex);
        while (!flight->done) {
            if (isCancelled(cancel)) {
                response.cancelled = true;
                response.error = "cancelled";
                return response;
            }
            flight->cv.wait_for(lock, std::chrono::milliseconds(50));
        }
        return flight->result;
    }

    HttpResponse result;
    try {
        result = executeTransportWithRetries(request, cancel);
        if (result.httpOk() && ttl > 0 && cache) {
            CachedResponse entry;
            entry.statusCode = result.statusCode;
            entry.contentType = result.contentType;
            entry.body = result.body;
            entry.effectiveUrl = result.effectiveUrl;
            entry.headers = result.headers;
            cache->put(request.url, entry, ttl);
        }
    } catch (...) {
        result = HttpResponse{};
        result.error = "unexpected exception during HTTP execution";
    }

    {
        std::lock_guard<std::mutex> lock(inflightMutex_);
        std::lock_guard<std::mutex> flightLock(flight->mutex);
        flight->result = result;
        flight->done = true;
        flight->cv.notify_all();
        inflight_.erase(key);
    }
    return result;
}

}  // namespace stockdata
