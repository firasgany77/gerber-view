// Minimal read-only .zip support (stored + deflate entries, zip64 sizes).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace zipr {

struct Entry {
    std::string name;  // path inside the archive ('/' separated)
    uint64_t size = 0;
    uint64_t csize = 0;
    uint16_t method = 0;
    uint64_t localOffset = 0;
    bool isDir() const { return !name.empty() && (name.back() == '/' || name.back() == '\\'); }
};

class Reader {
public:
    // Opens an archive (UTF-8 path). Returns false and sets err on failure.
    bool Open(const std::string& path, std::string& err);
    const std::vector<Entry>& Entries() const { return entries; }
    // Extracts one entry (at most maxSize bytes uncompressed).
    bool Read(const Entry& e, std::string& out, std::string& err, uint64_t maxSize) const;

private:
    std::string data;
    std::vector<Entry> entries;
};

}  // namespace zipr
