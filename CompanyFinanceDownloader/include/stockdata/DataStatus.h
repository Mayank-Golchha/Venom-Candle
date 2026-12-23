#pragma once

#include <chrono>
#include <cstddef>
#include <ctime>
#include <string>

namespace stockdata {

/// Outcome of acquiring one dataset. Never use a status to imply data exists:
/// check `meta.recordCount` / container emptiness as well.
enum class DataStatus {
    NotRequested,     ///< toggle off, or dataset not applicable (e.g. equity quote for an index)
    Success,          ///< all requested parts fetched and parsed
    Partial,          ///< some data retrieved, some page/attachment/chunk failed or rows lacked fields
    Empty,            ///< source answered successfully with zero records
    Unavailable,      ///< feature/endpoint/row not available at source (404/410, no XBRL, no F&O)
    Failed,           ///< network error, invalid payload, or 5xx exhaustion
    RateLimited,      ///< HTTP 429 persisted after Retry-After attempts
    AccessRestricted  ///< HTTP 401/403 (bot manager, login or terms restriction) - never bypassed
};

const char* toString(DataStatus status);

/// True when the dataset holds usable data (even if incomplete).
inline bool hasUsableData(DataStatus s) { return s == DataStatus::Success || s == DataStatus::Partial; }

inline std::string nowIso8601Utc() {
    using namespace std::chrono;
    auto now = system_clock::now();
    auto secs = time_point_cast<seconds>(now);
    std::time_t t = system_clock::to_time_t(secs);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return std::string(buf);
}

inline long long unixNowSeconds() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

/// Metadata attached to every dataset.
struct DatasetMeta {
    DataStatus status = DataStatus::NotRequested;
    std::string sourceUrl;         ///< last URL used (or attempted)
    std::string retrievedAt;       ///< ISO-8601 UTC when this process obtained the data
    std::string dataAsOf;          ///< timestamp/date reported by the source itself
    std::string lastSuccessfulAt;  ///< ISO-8601 UTC of the last successful retrieval for this meta
    std::string error;             ///< human readable error from the last failure (empty if none)
    std::size_t recordCount = 0;   ///< number of records represented by the dataset
    bool stale = false;            ///< true when the payload came from cache (not freshly fetched)
    bool fromCache = false;        ///< true when served from the cache
    std::string notes;             ///< units, truncation, caveats

    bool requested() const { return status != DataStatus::NotRequested; }
};

}  // namespace stockdata
