#include "brokers/common/RestClient.h"
#include "brokers/common/DefaultCaBundle.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>

#include <curl/curl.h>

namespace vc::brokers::common {

namespace {

std::once_flag g_curlOnce;

void ensureCurlGlobal() {
    std::call_once(g_curlOnce, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

// One reusable easy handle per thread keeps libcurl's connection cache, DNS
// cache and TLS session alive between requests (notably history chunking).
CURL* acquireCurlHandle() {
    struct Holder {
        CURL* handle = nullptr;
        ~Holder() { if (handle) curl_easy_cleanup(handle); }
    };
    thread_local Holder holder;
    if (!holder.handle) holder.handle = curl_easy_init();
    else curl_easy_reset(holder.handle);
    return holder.handle;
}

size_t writeCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    const size_t bytes = size * nmemb;
    auto* sink = static_cast<std::string*>(userdata);
    try { sink->append(ptr, bytes); } catch (...) { return 0; }
    return bytes;
}

struct HeaderSink {
    std::vector<RestClient::Header>* headers = nullptr;
};

size_t headerCallback(char* buffer, size_t size, size_t nitems, void* userdata) {
    const size_t bytes = size * nitems;
    auto* sink = static_cast<HeaderSink*>(userdata);
    if (!sink || !sink->headers) return bytes;
    std::string_view line(buffer, bytes);
    const std::size_t colon = line.find(':');
    if (colon == std::string_view::npos) return bytes; // status line / blank line
    std::string name(line.substr(0, colon));
    std::string value(line.substr(colon + 1));
    auto trim = [](std::string& text) {
        const auto notSpace = [](unsigned char ch) { return !std::isspace(ch); };
        text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
        text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
    };
    trim(name);
    trim(value);
    if (!name.empty()) sink->headers->push_back({std::move(name), std::move(value)});
    return bytes;
}

struct XferState {
    RestClient::CancelPredicate cancelled;
};

int xferInfo(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* state = static_cast<XferState*>(clientp);
    if (state && state->cancelled) {
        try { if (state->cancelled()) return 1; } catch (...) { return 1; }
    }
    return 0;
}

std::string joinUrl(std::string base, std::string_view path) {
    if (base.empty()) return std::string(path);
    if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0) return std::string(path);
    if (!base.empty() && base.back() == '/' && !path.empty() && path.front() == '/') base.pop_back();
    else if (!base.empty() && base.back() != '/' && !path.empty() && path.front() != '/') base.push_back('/');
    return base + std::string(path);
}

bool hasHeader(const std::vector<RestClient::Header>& headers, std::string_view name) {
    for (const auto& header : headers) {
        if (header.name.size() != name.size()) continue;
        bool equal = true;
        for (std::size_t i = 0; i < name.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(header.name[i])) !=
                std::tolower(static_cast<unsigned char>(name[i]))) {
                equal = false;
                break;
            }
        }
        if (equal) return true;
    }
    return false;
}

} // namespace

RestClient::RestClient(Options options) : m_options(std::move(options)) {
    ensureCurlGlobal();
}

RestClient::~RestClient() { shutdown(); }

void RestClient::setOptions(Options options) {
    std::lock_guard lock(m_optionsMutex);
    m_options = std::move(options);
}

RestClient::Options RestClient::options() const {
    std::lock_guard lock(m_optionsMutex);
    return m_options;
}

void RestClient::setBaseUrl(std::string baseUrl) {
    std::lock_guard lock(m_optionsMutex);
    m_options.baseUrl = std::move(baseUrl);
}

void RestClient::setDefaultHeaders(std::vector<Header> headers) {
    std::lock_guard lock(m_optionsMutex);
    m_options.defaultHeaders = std::move(headers);
}

void RestClient::setTimeoutSeconds(long seconds) noexcept {
    std::lock_guard lock(m_optionsMutex);
    m_options.timeoutSeconds = seconds;
}

RestClient::Response RestClient::execute(const Request& request,
                                         CancelPredicate cancelled) const {
    ensureCurlGlobal();
    Response response;

    Options options;
    { std::lock_guard lock(m_optionsMutex); options = m_options; }

    CURL* curl = acquireCurlHandle();
    if (!curl) { response.error = "curl_easy_init failed"; return response; }

    std::vector<Header> headers = options.defaultHeaders;
    headers.insert(headers.end(), request.headers.begin(), request.headers.end());
    if (!request.body.empty() && !hasHeader(headers, "Content-Type"))
        headers.push_back({"Content-Type", "application/json"});

    curl_slist* headerList = nullptr;
    for (const auto& header : headers) {
        const std::string line = header.name + ": " + header.value;
        headerList = curl_slist_append(headerList, line.c_str());
    }

    const std::string url = joinUrl(options.baseUrl, request.pathOrUrl);
    XferState xfer{std::move(cancelled)};
    HeaderSink headerSink{&response.headers};

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCallback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &headerSink);

    const long timeout = request.timeoutSeconds > 0 ? request.timeoutSeconds : options.timeoutSeconds;
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, timeout);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, (request.followRedirects && options.followRedirects) ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfo);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &xfer);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

    if (!options.userAgent.empty()) curl_easy_setopt(curl, CURLOPT_USERAGENT, options.userAgent.c_str());
    if (!options.verifyPeer) {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else {
        const std::filesystem::path caPath = options.caPath.empty()
            ? bundledCaBundlePath() : caBundlePathFromUtf8(options.caPath);
        if (!caPath.empty()) {
            const std::string caPathUtf8 = caBundlePathString(caPath);
            curl_easy_setopt(curl, CURLOPT_CAINFO, caPathUtf8.c_str());
        }
    }

    switch (request.method) {
    case Method::Get:
        curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
        break;
    case Method::Post:
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        break;
    case Method::Put:
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
        break;
    case Method::Delete:
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
        break;
    case Method::Patch:
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PATCH");
        break;
    }

    if (!request.body.empty()) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.body.size()));
    }

    const CURLcode code = curl_easy_perform(curl);
    if (code != CURLE_OK) {
        response.error = curl_easy_strerror(code);
        response.cancelled = (code == CURLE_ABORTED_BY_CALLBACK);
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
    }

    curl_slist_free_all(headerList);
    return response;
}

RestClient::Response RestClient::get(std::string_view pathOrUrl,
                                     CancelPredicate cancelled) const {
    Request request;
    request.method = Method::Get;
    request.pathOrUrl = std::string(pathOrUrl);
    return execute(request, std::move(cancelled));
}

RestClient::Response RestClient::postJson(std::string_view pathOrUrl,
                                          std::string_view jsonBody,
                                          CancelPredicate cancelled) const {
    Request request;
    request.method = Method::Post;
    request.pathOrUrl = std::string(pathOrUrl);
    request.body = std::string(jsonBody);
    return execute(request, std::move(cancelled));
}

RestClient::Response RestClient::putJson(std::string_view pathOrUrl,
                                         std::string_view jsonBody,
                                         CancelPredicate cancelled) const {
    Request request;
    request.method = Method::Put;
    request.pathOrUrl = std::string(pathOrUrl);
    request.body = std::string(jsonBody);
    return execute(request, std::move(cancelled));
}

RestClient::Response RestClient::deleteRequest(std::string_view pathOrUrl,
                                               CancelPredicate cancelled) const {
    Request request;
    request.method = Method::Delete;
    request.pathOrUrl = std::string(pathOrUrl);
    return execute(request, std::move(cancelled));
}

void RestClient::ensureWorker() {
    if (m_workerRunning.exchange(true)) return;
    m_workerStop.store(false);
    m_worker = std::thread([this] { workerLoop(); });
}

bool RestClient::enqueue(Request request, AsyncCallback callback,
                         CancelPredicate cancelled) {
    if (!callback) return false;
    if (m_workerStop.load()) return false;
    ensureCurlGlobal();

    std::size_t limit = 256;
    { std::lock_guard lock(m_optionsMutex); limit = m_options.maxAsyncQueue; }
    {
        std::lock_guard lock(m_queueMutex);
        if (m_workerStop.load() || m_queue.size() >= limit) return false;
        m_queue.push_back({std::move(request), std::move(callback), std::move(cancelled)});
    }
    ensureWorker();
    m_queueCv.notify_one();
    return true;
}

void RestClient::workerLoop() {
    for (;;) {
        AsyncJob job;
        {
            std::unique_lock lock(m_queueMutex);
            m_queueCv.wait(lock, [this] { return m_workerStop.load() || !m_queue.empty(); });
            if (m_workerStop.load() && m_queue.empty()) return;
            if (m_queue.empty()) continue;
            job = std::move(m_queue.front());
            m_queue.pop_front();
        }
        Response response;
        try {
            response = execute(job.request, std::move(job.cancelled));
        } catch (...) {
            response.error = "unexpected REST client failure";
        }
        try { job.callback(std::move(response)); } catch (...) {}
    }
}

void RestClient::shutdown() noexcept {
    if (m_workerStop.exchange(true)) {
        if (m_worker.joinable() && m_worker.get_id() != std::this_thread::get_id()) m_worker.join();
        return;
    }
    { std::lock_guard lock(m_queueMutex); m_queue.clear(); }
    m_queueCv.notify_all();
    if (m_worker.joinable()) {
        if (m_worker.get_id() == std::this_thread::get_id()) m_worker.detach();
        else m_worker.join();
    }
    m_workerRunning.store(false);
}

} // namespace vc::brokers::common
