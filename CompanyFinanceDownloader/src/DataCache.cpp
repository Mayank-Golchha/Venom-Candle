#include "stockdata/DataCache.h"

#include <algorithm>
#include <chrono>
#include <sstream>

#include "stockdata/DataStatus.h"

#ifdef STOCKDATA_HAVE_SQLITE
#include <sqlite3.h>
#endif

namespace stockdata {

namespace {

long long steadyMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string serializeHeaders(const std::map<std::string, std::string>& headers) {
    std::ostringstream os;
    for (const auto& kv : headers) {
        std::string value = kv.second;
        std::replace(value.begin(), value.end(), '\n', ' ');
        std::replace(value.begin(), value.end(), '\r', ' ');
        os << kv.first << '\t' << value << '\n';
    }
    return os.str();
}

std::map<std::string, std::string> deserializeHeaders(const std::string& text) {
    std::map<std::string, std::string> headers;
    std::istringstream is(text);
    std::string line;
    while (std::getline(is, line)) {
        auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        headers[line.substr(0, tab)] = line.substr(tab + 1);
    }
    return headers;
}

}  // namespace

// ---------------------------------------------------------------------------
// MemoryCache
// ---------------------------------------------------------------------------

bool MemoryCache::get(const std::string& key, long ttlSeconds, CachedResponse& out, long& ageSeconds) {
    if (ttlSeconds <= 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    const long long age = (steadyMs() - it->second.storedAt) / 1000;
    const long long effectiveTtl = std::min<long long>(ttlSeconds, it->second.ttlSeconds);
    if (age > effectiveTtl) {
        entries_.erase(it);
        return false;
    }
    out = it->second.response;
    ageSeconds = static_cast<long>(std::max<long long>(0, age));
    return true;
}

void MemoryCache::put(const std::string& key, const CachedResponse& value, long ttlSeconds) {
    if (ttlSeconds <= 0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    Entry entry;
    entry.response = value;
    entry.storedAt = steadyMs();
    entry.ttlSeconds = ttlSeconds;
    entries_[key] = std::move(entry);
}

void MemoryCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
}

// ---------------------------------------------------------------------------
// SqliteCache
// ---------------------------------------------------------------------------

bool sqliteCacheSupported() {
#ifdef STOCKDATA_HAVE_SQLITE
    return true;
#else
    return false;
#endif
}

#ifdef STOCKDATA_HAVE_SQLITE

struct SqliteCache::Impl {
    sqlite3* db = nullptr;
    ~Impl() {
        if (db) sqlite3_close(db);
    }
};

SqliteCache::SqliteCache(const std::string& dbPath) : impl_(new Impl()) {
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(dbPath.c_str(), &impl_->db, flags, nullptr) != SQLITE_OK) {
        setError(std::string("sqlite open failed: ") + (impl_->db ? sqlite3_errmsg(impl_->db) : "unknown"));
        return;
    }
    const char* ddl =
        "CREATE TABLE IF NOT EXISTS http_cache ("
        "cache_key TEXT PRIMARY KEY, status INTEGER NOT NULL, content_type TEXT, body BLOB NOT NULL, "
        "effective_url TEXT, headers TEXT, stored_at INTEGER NOT NULL, ttl INTEGER NOT NULL)";
    char* err = nullptr;
    if (sqlite3_exec(impl_->db, ddl, nullptr, nullptr, &err) != SQLITE_OK) {
        setError(std::string("sqlite ddl failed: ") + (err ? err : "unknown"));
        if (err) sqlite3_free(err);
    }
    sqlite3_busy_timeout(impl_->db, 3000);
}

SqliteCache::~SqliteCache() = default;

void SqliteCache::setError(const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    lastError_ = message;
}

bool SqliteCache::available() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return impl_ && impl_->db != nullptr && lastError_.empty();
}

bool SqliteCache::get(const std::string& key, long ttlSeconds, CachedResponse& out, long& ageSeconds) {
    if (ttlSeconds <= 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!impl_ || !impl_->db) return false;
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT status, content_type, body, effective_url, headers, stored_at, ttl FROM http_cache WHERE cache_key = ?";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const long long storedAt = sqlite3_column_int64(stmt, 5);
        const long long storedTtl = sqlite3_column_int64(stmt, 6);
        const long long now = unixNowSeconds();
        const long long age = now - storedAt;
        const long long effectiveTtl = std::min<long long>(ttlSeconds, storedTtl);
        if (age >= 0 && age <= effectiveTtl) {
            out.statusCode = sqlite3_column_int(stmt, 0);
            const unsigned char* ct = sqlite3_column_text(stmt, 1);
            out.contentType = ct ? reinterpret_cast<const char*>(ct) : "";
            const void* blob = sqlite3_column_blob(stmt, 2);
            const int bytes = sqlite3_column_bytes(stmt, 2);
            out.body.assign(blob ? static_cast<const char*>(blob) : "", static_cast<std::size_t>(bytes));
            const unsigned char* url = sqlite3_column_text(stmt, 3);
            out.effectiveUrl = url ? reinterpret_cast<const char*>(url) : "";
            const unsigned char* hdr = sqlite3_column_text(stmt, 4);
            out.headers = deserializeHeaders(hdr ? reinterpret_cast<const char*>(hdr) : "");
            ageSeconds = static_cast<long>(age);
            found = true;
        }
    }
    sqlite3_finalize(stmt);
    return found;
}

void SqliteCache::put(const std::string& key, const CachedResponse& value, long ttlSeconds) {
    if (ttlSeconds <= 0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!impl_ || !impl_->db) return;
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO http_cache (cache_key, status, content_type, body, effective_url, headers, stored_at, ttl) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?)";
    if (sqlite3_prepare_v2(impl_->db, sql, -1, &stmt, nullptr) != SQLITE_OK) return;
    const std::string headers = serializeHeaders(value.headers);
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, static_cast<int>(value.statusCode));
    sqlite3_bind_text(stmt, 3, value.contentType.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, 4, value.body.data(), static_cast<int>(value.body.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, value.effectiveUrl.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, headers.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 7, unixNowSeconds());
    sqlite3_bind_int64(stmt, 8, ttlSeconds);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);
}

void SqliteCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!impl_ || !impl_->db) return;
    sqlite3_exec(impl_->db, "DELETE FROM http_cache", nullptr, nullptr, nullptr);
}

#else  // !STOCKDATA_HAVE_SQLITE

struct SqliteCache::Impl {};

SqliteCache::SqliteCache(const std::string& /*dbPath*/) : impl_(new Impl()) {
    lastError_ = "built without SQLite3 support (STOCKDATA_HAVE_SQLITE not defined)";
}

SqliteCache::~SqliteCache() = default;
void SqliteCache::setError(const std::string& message) { lastError_ = message; }
bool SqliteCache::available() const { return false; }
bool SqliteCache::get(const std::string&, long, CachedResponse&, long&) { return false; }
void SqliteCache::put(const std::string&, const CachedResponse&, long) {}
void SqliteCache::clear() {}

#endif

}  // namespace stockdata
