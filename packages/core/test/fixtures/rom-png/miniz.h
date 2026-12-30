// Host adapter for a single IDAT fixture. Use stb for inflation and expose
// the same 32 KiB output windows as the ROM to the real scanline decoder.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C" int stbi_zlib_decode_buffer(char *, int, const char *, int);
using mz_uint32 = std::uint32_t;
enum tinfl_status { TINFL_STATUS_FAILED = -1, TINFL_STATUS_DONE, TINFL_STATUS_NEEDS_MORE_INPUT, TINFL_STATUS_HAS_MORE_OUTPUT };
constexpr unsigned TINFL_LZ_DICT_SIZE = 32768, TINFL_FLAG_PARSE_ZLIB_HEADER = 1, TINFL_FLAG_HAS_MORE_INPUT = 2;
struct tinfl_decompressor { int size, offset; };
inline void tinfl_init(tinfl_decompressor *d) { d->size = d->offset = 0; }
// Allow a test to fragment the heap after the output plane has been allocated.
inline void (*beforePngInflate)() = nullptr;
inline tinfl_status tinfl_decompress(tinfl_decompressor *d, const unsigned char *in, std::size_t *input,
                                     unsigned char *, unsigned char *out, std::size_t *output, mz_uint32) {
    static char buffer[1024 * 1024];
    if (!d->size) {
        if (beforePngInflate) beforePngInflate();
        d->size = stbi_zlib_decode_buffer(buffer, sizeof(buffer), reinterpret_cast<const char *>(in), int(*input));
        if (d->size <= 0) { *output = 0; return TINFL_STATUS_FAILED; }
    }
    const auto left = std::size_t(d->size - d->offset);
    if (*output > left) *output = left;
    std::memcpy(out, buffer + d->offset, *output);
    d->offset += int(*output);
    return d->offset == d->size ? TINFL_STATUS_DONE : TINFL_STATUS_HAS_MORE_OUTPUT;
}
