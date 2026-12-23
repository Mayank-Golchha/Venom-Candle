#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace stockdata {

struct ZipEntryInfo {
    std::string name;
    std::size_t compressedSize = 0;
    std::size_t uncompressedSize = 0;
    int method = 0;
};

/// Minimal read-only ZIP support for exchange bhavcopy archives (single CSV member).
/// Supports stored (0) and deflate (8) entries; no ZIP64, no encryption.
class ZipReader {
public:
    static bool listEntries(const std::string& zipBytes, std::vector<ZipEntryInfo>& entries, std::string& error);
    /// Extracts the first non-directory entry. `maxBytes` guards against decompression bombs.
    static bool extractFirstFile(const std::string& zipBytes, std::string& outName, std::string& outData,
                                 std::string& error, std::size_t maxBytes = 64u * 1024u * 1024u);
};

}  // namespace stockdata
