#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace stockdata {

/// Cached HTTP payload (successful responses only).
struct CachedResponse {
    long statusCode = 200;
    std::string contentType;
    std::string body;
    std::string effectiveUrl;
    std::map<std::string, std::string> headers;
};

/// Response cache used by HttpClient. Implementations must be thread-safe.
class ICache {
public:
    virtual ~ICache() = default;
    /// Returns true and fills `out` when a non-expired entry exists. `ageSeconds` = seconds since stored.
    virtual bool get(const std::string& key, long ttlSeconds, CachedResponse& out, long& ageSeconds) = 0;
    virtual void put(const std::string& key, const CachedResponse& value, long ttlSeconds) = 0;
    virtual void clear() = 0;
};

/// In-process TTL cache.
class MemoryCache : public ICache {
public:
    bool get(const std::string& key, long ttlSeconds, CachedResponse& out, long& ageSeconds) override;
    void put(const std::string& key, const CachedResponse& value, long ttlSeconds) override;
    void clear() override;

private:
    struct Entry {
        CachedResponse response;
        long long storedAt = 0;
        long ttlSeconds = 0;
    };
    std::mutex mutex_;
    std::map<std::string, Entry> entries_;
};

/// Persistent SQLite cache (available when built with SQLite3, see STOCKDATA_HAVE_SQLITE).
class SqliteCache : public ICache {
public:
    explicit SqliteCache(const std::string& dbPath);
    ~SqliteCache() override;
    SqliteCache(const SqliteCache&) = delete;
    SqliteCache& operator=(const SqliteCache&) = delete;

    bool available() const;
    const std::string& lastError() const { return lastError_; }

    bool get(const std::string& key, long ttlSeconds, CachedResponse& out, long& ageSeconds) override;
    void put(const std::string& key, const CachedResponse& value, long ttlSeconds) override;
    void clear() override;

private:
    void setError(const std::string& message);
    struct Impl;
    std::unique_ptr<Impl> impl_;
    mutable std::mutex mutex_;
    std::string lastError_;
};

bool sqliteCacheSupported();

}  // namespace stockdata
