#include "Inflate.h"

#include <climits>

// Only stb_image's zlib part is used (it comes with PNG). Static: SDL has its own copy
#if defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4505) // functions that aren't used
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"
#if defined(__GNUC__) && !defined(_MSC_VER)
#pragma GCC diagnostic pop
#endif

namespace mkqa {

bool inflate(const uint8_t* data, size_t bytes, uint8_t* out, size_t outBytes) {
    if (bytes > INT_MAX || outBytes > INT_MAX) return false;
    char nothing = 0; // an empty file
    char* target = outBytes ? reinterpret_cast<char*>(out) : &nothing;
    const int size = stbi_zlib_decode_noheader_buffer(target, static_cast<int>(outBytes), reinterpret_cast<const char*>(data), static_cast<int>(bytes));
    return size >= 0 && static_cast<size_t>(size) == outBytes;
}

} // namespace mkqa

#if defined(_MSC_VER)
#pragma warning(pop)
#endif
