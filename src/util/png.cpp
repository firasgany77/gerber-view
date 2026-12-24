#include "png.h"

#include <mutex>

#include "fileio.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../../third_party/stb_image.h"
#include "../../third_party/stb_image_write.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace png {

static void appendCb(void* ctx, void* data, int size) { static_cast<std::string*>(ctx)->append((const char*)data, size); }

bool Encode(const uint8_t* rgba, int w, int h, int stride, std::string& out, int level) {
    // stbi_write_png_compression_level is a global: set it once (fast, like Go's BestSpeed)
    static std::once_flag once;
    std::call_once(once, [level] { stbi_write_png_compression_level = level; });
    out.clear();
    return stbi_write_png_to_func(appendCb, &out, w, h, 4, rgba, stride) != 0;
}

bool Write(const std::string& path, const uint8_t* rgba, int w, int h, int stride, int level) {
    std::string buf;
    if (!Encode(rgba, w, h, stride, buf, level)) return false;
    return fio::WriteFile(path, buf);
}

bool Decode(const std::string& data, std::vector<uint8_t>& rgba, int& w, int& h) {
    int n;
    unsigned char* p = stbi_load_from_memory((const unsigned char*)data.data(), (int)data.size(), &w, &h, &n, 4);
    if (!p) return false;
    rgba.assign(p, p + (size_t)w * h * 4);
    stbi_image_free(p);
    return true;
}

bool Inflate(const char* in, size_t n, size_t expected, std::string& out) {
    if (n > 0x7fffffff || expected > 0x7fffffff) return false;
    if (expected > 0) {
        out.resize(expected);
        int r = stbi_zlib_decode_noheader_buffer(&out[0], (int)expected, in, (int)n);
        if (r >= 0) {
            out.resize((size_t)r);
            return true;
        }
    }
    int len = 0;
    char* p = stbi_zlib_decode_noheader_malloc(in, (int)n, &len);
    if (!p) return false;
    out.assign(p, (size_t)len);
    STBI_FREE(p);
    return true;
}

}  // namespace png
