#include "stockdata/ZipReader.h"

#include <cstdint>
#include <cstring>

#include <zlib.h>

namespace stockdata {

namespace {

std::uint16_t rd16(const std::string& b, std::size_t off) {
    return static_cast<std::uint16_t>(static_cast<unsigned char>(b[off]) |
                                      (static_cast<unsigned char>(b[off + 1]) << 8));
}

std::uint32_t rd32(const std::string& b, std::size_t off) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(b[off])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[off + 1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[off + 2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[off + 3])) << 24);
}

struct CentralEntry {
    ZipEntryInfo info;
    std::uint16_t flags = 0;
    std::uint32_t localOffset = 0;
};

bool readCentralDirectory(const std::string& zip, std::vector<CentralEntry>& out, std::string& error) {
    if (zip.size() < 22) {
        error = "zip too small";
        return false;
    }
    // End of central directory record: search backwards (comment can be up to 65535 bytes).
    const std::size_t searchLimit = zip.size() > 65557 ? zip.size() - 65557 : 0;
    std::size_t eocd = std::string::npos;
    for (std::size_t i = zip.size() - 22;; --i) {
        if (rd32(zip, i) == 0x06054b50u) {
            eocd = i;
            break;
        }
        if (i == searchLimit) break;
    }
    if (eocd == std::string::npos) {
        error = "zip end-of-central-directory not found";
        return false;
    }
    const std::uint16_t totalEntries = rd16(zip, eocd + 10);
    const std::uint32_t cdSize = rd32(zip, eocd + 12);
    const std::uint32_t cdOffset = rd32(zip, eocd + 16);
    if (totalEntries == 0xFFFF || cdOffset == 0xFFFFFFFFu || cdSize == 0xFFFFFFFFu) {
        error = "ZIP64 archives are not supported";
        return false;
    }
    if (static_cast<std::size_t>(cdOffset) + cdSize > zip.size()) {
        error = "zip central directory out of bounds";
        return false;
    }
    std::size_t pos = cdOffset;
    const std::size_t cdEnd = static_cast<std::size_t>(cdOffset) + cdSize;
    for (int i = 0; i < totalEntries; ++i) {
        if (pos + 46 > cdEnd || rd32(zip, pos) != 0x02014b50u) {
            error = "corrupt zip central directory";
            return false;
        }
        CentralEntry entry;
        entry.flags = rd16(zip, pos + 8);
        entry.info.method = rd16(zip, pos + 10);
        entry.info.compressedSize = rd32(zip, pos + 20);
        entry.info.uncompressedSize = rd32(zip, pos + 24);
        const std::uint16_t nameLen = rd16(zip, pos + 28);
        const std::uint16_t extraLen = rd16(zip, pos + 30);
        const std::uint16_t commentLen = rd16(zip, pos + 32);
        entry.localOffset = rd32(zip, pos + 42);
        if (pos + 46 + nameLen > cdEnd) {
            error = "corrupt zip entry name";
            return false;
        }
        entry.info.name = zip.substr(pos + 46, nameLen);
        out.push_back(std::move(entry));
        pos += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool inflateRaw(const std::string& src, std::size_t expectedSize, std::string& out, std::string& error) {
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        error = "zlib inflateInit2 failed";
        return false;
    }
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(src.data()));
    zs.avail_in = static_cast<uInt>(src.size());
    out.clear();
    out.reserve(expectedSize > 0 && expectedSize < (64u << 20) ? expectedSize : 4096);
    char buffer[16384];
    int rc = Z_OK;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buffer);
        zs.avail_out = sizeof(buffer);
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            inflateEnd(&zs);
            error = "zlib inflate failed (code " + std::to_string(rc) + ")";
            return false;
        }
        const std::size_t produced = sizeof(buffer) - zs.avail_out;
        if (out.size() + produced > (64u << 20)) {
            inflateEnd(&zs);
            error = "zip entry exceeds size limit";
            return false;
        }
        out.append(buffer, produced);
    } while (rc != Z_STREAM_END && zs.avail_in > 0);
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) {
        error = "truncated deflate stream";
        return false;
    }
    return true;
}

}  // namespace

bool ZipReader::listEntries(const std::string& zipBytes, std::vector<ZipEntryInfo>& entries, std::string& error) {
    entries.clear();
    error.clear();
    std::vector<CentralEntry> central;
    if (!readCentralDirectory(zipBytes, central, error)) return false;
    for (const auto& e : central) entries.push_back(e.info);
    return true;
}

bool ZipReader::extractFirstFile(const std::string& zipBytes, std::string& outName, std::string& outData,
                                 std::string& error, std::size_t maxBytes) {
    outName.clear();
    outData.clear();
    error.clear();
    std::vector<CentralEntry> central;
    if (!readCentralDirectory(zipBytes, central, error)) return false;
    for (const auto& entry : central) {
        if (!entry.info.name.empty() && entry.info.name.back() == '/') continue;
        if (entry.info.name.rfind("__MACOSX", 0) == 0) continue;
        if (entry.flags & 1u) {
            error = "encrypted zip entries are not supported";
            return false;
        }
        if (entry.info.uncompressedSize > maxBytes) {
            error = "zip entry exceeds size limit";
            return false;
        }
        const std::size_t lo = entry.localOffset;
        if (lo + 30 > zipBytes.size() || rd32(zipBytes, lo) != 0x04034b50u) {
            error = "corrupt zip local header";
            return false;
        }
        const std::uint16_t nameLen = rd16(zipBytes, lo + 26);
        const std::uint16_t extraLen = rd16(zipBytes, lo + 28);
        const std::size_t dataStart = lo + 30 + nameLen + extraLen;
        const std::size_t dataEnd = dataStart + entry.info.compressedSize;
        if (dataEnd > zipBytes.size()) {
            error = "zip entry data out of bounds";
            return false;
        }
        const std::string compressed = zipBytes.substr(dataStart, entry.info.compressedSize);
        outName = entry.info.name;
        if (entry.info.method == 0) {
            outData = compressed;
            return true;
        }
        if (entry.info.method == 8) {
            if (!inflateRaw(compressed, entry.info.uncompressedSize, outData, error)) {
                outData.clear();
                return false;
            }
            return true;
        }
        error = "unsupported zip compression method " + std::to_string(entry.info.method);
        return false;
    }
    error = "zip archive contains no files";
    return false;
}

}  // namespace stockdata
