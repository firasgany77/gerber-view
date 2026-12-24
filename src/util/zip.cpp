#include "zip.h"

#include <cstring>

#include "fileio.h"
#include "png.h"

namespace zipr {

static uint16_t u16(const std::string& d, size_t o) { return uint16_t((uint8_t)d[o] | (uint8_t)d[o + 1] << 8); }
static uint32_t u32(const std::string& d, size_t o) { return uint32_t(u16(d, o)) | uint32_t(u16(d, o + 2)) << 16; }
static uint64_t u64(const std::string& d, size_t o) { return uint64_t(u32(d, o)) | uint64_t(u32(d, o + 4)) << 32; }

bool Reader::Open(const std::string& path, std::string& err) {
    entries.clear();
    if (!fio::ReadFile(path, data)) {
        err = "cannot read file";
        return false;
    }
    // find the end of central directory record
    if (data.size() < 22) {
        err = "not a valid zip file";
        return false;
    }
    size_t eocd = std::string::npos;
    size_t lo = data.size() > 22 + 65535 ? data.size() - 22 - 65535 : 0;
    for (size_t i = data.size() - 22 + 1; i-- > lo;) {
        if (u32(data, i) == 0x06054b50) {
            eocd = i;
            break;
        }
    }
    if (eocd == std::string::npos) {
        err = "not a valid zip file";
        return false;
    }
    uint64_t count = u16(data, eocd + 10);
    uint64_t cdOff = u32(data, eocd + 16);
    // zip64 end of central directory
    if ((cdOff == 0xFFFFFFFF || count == 0xFFFF) && eocd >= 20 && u32(data, eocd - 20) == 0x07064b50) {
        uint64_t z64 = u64(data, eocd - 20 + 8);
        if (z64 + 56 <= data.size() && u32(data, (size_t)z64) == 0x06064b50) {
            count = u64(data, (size_t)z64 + 32);
            cdOff = u64(data, (size_t)z64 + 48);
        }
    }
    size_t p = (size_t)cdOff;
    for (uint64_t k = 0; k < count; k++) {
        if (p + 46 > data.size() || u32(data, p) != 0x02014b50) {
            err = "corrupt zip central directory";
            return false;
        }
        Entry e;
        e.method = u16(data, p + 10);
        e.csize = u32(data, p + 20);
        e.size = u32(data, p + 24);
        size_t nameLen = u16(data, p + 28), extraLen = u16(data, p + 30), commentLen = u16(data, p + 32);
        e.localOffset = u32(data, p + 42);
        if (p + 46 + nameLen + extraLen > data.size()) {
            err = "corrupt zip central directory";
            return false;
        }
        e.name = data.substr(p + 46, nameLen);
        // zip64 extra field
        size_t x = p + 46 + nameLen, xe = x + extraLen;
        while (x + 4 <= xe) {
            uint16_t id = u16(data, x), sz = u16(data, x + 2);
            if (id == 0x0001) {
                size_t q = x + 4;
                if (e.size == 0xFFFFFFFF && q + 8 <= x + 4 + sz) { e.size = u64(data, q); q += 8; }
                if (e.csize == 0xFFFFFFFF && q + 8 <= x + 4 + sz) { e.csize = u64(data, q); q += 8; }
                if (e.localOffset == 0xFFFFFFFF && q + 8 <= x + 4 + sz) { e.localOffset = u64(data, q); }
            }
            x += 4 + sz;
        }
        entries.push_back(e);
        p += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool Reader::Read(const Entry& e, std::string& out, std::string& err, uint64_t maxSize) const {
    size_t p = (size_t)e.localOffset;
    if (p + 30 > data.size() || u32(data, p) != 0x04034b50) {
        err = "corrupt zip entry";
        return false;
    }
    size_t start = p + 30 + u16(data, p + 26) + u16(data, p + 28);
    if (start + e.csize > data.size()) {
        err = "corrupt zip entry";
        return false;
    }
    if (e.size > maxSize) {
        err = "file too large";
        return false;
    }
    if (e.method == 0) {
        out.assign(data, start, (size_t)e.csize);
        return true;
    }
    if (e.method == 8) {
        if (!png::Inflate(data.data() + start, (size_t)e.csize, (size_t)e.size, out)) {
            err = "zip: decompression failed";
            return false;
        }
        return true;
    }
    err = "zip: unsupported compression method";
    return false;
}

}  // namespace zipr
