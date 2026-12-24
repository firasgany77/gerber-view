// PNG encoding (stb_image_write) / decoding (stb_image).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace png {

// Encodes RGBA pixels (stride in bytes) as PNG into memory. level: zlib effort 1..9.
bool Encode(const uint8_t* rgba, int w, int h, int stride, std::string& out, int level = 2);
// Writes RGBA pixels to a PNG file (UTF-8 path).
bool Write(const std::string& path, const uint8_t* rgba, int w, int h, int stride, int level = 2);
// Decodes a PNG/other image into RGBA.
bool Decode(const std::string& data, std::vector<uint8_t>& rgba, int& w, int& h);

// Inflates a raw deflate stream (as stored in zip files). expected = uncompressed size if known.
bool Inflate(const char* in, size_t n, size_t expected, std::string& out);

}  // namespace png
