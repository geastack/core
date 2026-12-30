#include "image.h"
#include "memory.h"
#include "pixel.h"
#include "esp32/rom/tjpgd.h"
#include "stb_image.h"
#if GEA_EMBEDDED_ESP_JPEG
#include "esp_jpeg_dec.h"
#endif

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#if defined(_WIN32)
#include <malloc.h>
#endif
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" int gea_image_stats(char *, std::size_t);

static unsigned imageCounter(const std::string &key) {
    char fields[320];
    const int n = gea_image_stats(fields, sizeof(fields));
    assert(n > 0 && n < int(sizeof(fields)));
    const std::string snapshot = " " + std::string(fields);
    const auto offset = snapshot.find(" " + key + "=");
    assert(offset != std::string::npos);
    return std::stoul(snapshot.substr(offset + key.size() + 2));
}

namespace {
std::unordered_map<void *, std::size_t> allocations;
std::size_t liveBytes = 0, peakBytes = 0;
std::size_t largestBlock = SIZE_MAX;
int largeBudget = -1;
int prepareCalls = 0, decompCalls = 0, failureMode = 0;
std::vector<unsigned char> decodedRgb;
// Hardware-independent ROM callback fixture. stb prepares the fixture before
// allocation accounting starts; jd_decomp then emits ROM-shaped MCU blocks.
int width = 410, height = 502;
#if GEA_EMBEDDED_ESP_JPEG
int espFailureMode = 1, espOpenCalls = 0, espCloseCalls = 0;
jpeg_pixel_format_t espOutputFormat{};
#endif
}

static std::size_t capacity = SIZE_MAX;
namespace gea::framework::graphics {
unsigned heapProbes = 0;
std::size_t testLargestImageBlock() { ++heapProbes; return largestBlock; }
std::size_t testFreeImageRam() { return capacity > liveBytes ? capacity - liveBytes : 0; }
}

namespace gea::framework::memory {
void *Allocator::allocatePreferSpiram(std::size_t bytes, std::size_t alignment)
{
    if (bytes > largestBlock || (largeBudget == 0)) return nullptr;
    if (largeBudget > 0 && bytes >= 1024) --largeBudget;
    void *p = nullptr;
#if defined(_WIN32)
    // The Windows CRT has no posix_memalign; its aligned blocks go back
    // through _aligned_free (below).
    p = _aligned_malloc(std::max(bytes, std::size_t(1)), std::max(alignment, sizeof(void *)));
    if (!p) return nullptr;
#else
    if (posix_memalign(&p, std::max(alignment, sizeof(void *)), std::max(bytes, std::size_t(1)))) return nullptr;
#endif
    allocations[p] = bytes;
    liveBytes += bytes;
    peakBytes = std::max(peakBytes, liveBytes);
    return p;
}
void Allocator::free(void *p) noexcept
{
    if (!p) return;
    const auto it = allocations.find(p);
    assert(it != allocations.end());
    liveBytes -= it->second;
    allocations.erase(it);
#if defined(_WIN32)
    _aligned_free(p);
#else
    std::free(p);
#endif
}
}

#if GEA_EMBEDDED_ESP_JPEG
extern "C" jpeg_error_t jpeg_dec_open(jpeg_dec_config_t *config, jpeg_dec_handle_t *handle)
{
    ++espOpenCalls;
    assert(!config->scale.width && !config->scale.height && !config->clipper.width && !config->clipper.height);
    assert(config->rotate == JPEG_ROTATE_0D && !config->block_enable);
    espOutputFormat = config->output_type;
    if (espFailureMode == 1) return JPEG_ERR_FAIL;
    *handle = &espOutputFormat;
    return JPEG_ERR_OK;
}
extern "C" jpeg_error_t jpeg_dec_parse_header(jpeg_dec_handle_t handle, jpeg_dec_io_t *io, jpeg_dec_header_info_t *info)
{
    assert(handle && io->inbuf && io->inbuf_len > 0 && !io->outbuf);
    if (espFailureMode == 2) return JPEG_ERR_BAD_DATA;
    info->width = espFailureMode == 7 ? 0 : espFailureMode == 8 ? 65535 : width;
    info->height = espFailureMode == 8 ? 65535 : height;
    return JPEG_ERR_OK;
}
extern "C" jpeg_error_t jpeg_dec_get_outbuf_len(jpeg_dec_handle_t, int *bytes)
{
    *bytes = width * height * 2 + (espFailureMode == 4 ? 16 : 0);
    return espFailureMode == 3 ? JPEG_ERR_FAIL : JPEG_ERR_OK;
}
extern "C" jpeg_error_t jpeg_dec_process(jpeg_dec_handle_t, jpeg_dec_io_t *io)
{
    assert(reinterpret_cast<std::uintptr_t>(io->outbuf) % 16 == 0);
    for (int i = 0; i < width * height; ++i) {
        const auto *rgb = &decodedRgb[i * 3];
        const std::uint16_t value = ((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3);
        const bool bigEndian = espOutputFormat == JPEG_PIXEL_FORMAT_RGB565_BE;
        io->outbuf[i * 2] = bigEndian ? value >> 8 : value & 255;
        io->outbuf[i * 2 + 1] = bigEndian ? value & 255 : value >> 8;
        if (espFailureMode == 5) return JPEG_ERR_BAD_DATA;
    }
    io->out_size = width * height * 2 - (espFailureMode == 6 ? 2 : 0);
    return JPEG_ERR_OK;
}
extern "C" jpeg_error_t jpeg_dec_close(jpeg_dec_handle_t handle)
{
    assert(handle);
    ++espCloseCalls;
    return JPEG_ERR_OK;
}
#endif

extern "C" JRESULT jd_prepare(JDEC *jd, UINT (*input)(JDEC *, BYTE *, UINT), void *, UINT poolSize, void *device)
{
    ++prepareCalls;
    assert(poolSize == 8192);
    jd->device = device;
    BYTE prefix[3]{};
    assert(input(jd, prefix, 3) == 3 && prefix[0] == 0xff && prefix[1] == 0xd8);
    assert(input(jd, nullptr, 2) == 2);
    if (failureMode == 1) return JDR_FMT3;
    jd->width = width;
    jd->height = height;
    return JDR_OK;
}

extern "C" JRESULT jd_decomp(JDEC *jd, UINT (*output)(JDEC *, void *, JRECT *), BYTE scale)
{
    ++decompCalls;
    assert(scale == 0); // 502px must not become 251px.
    BYTE block[16 * 16 * 3];
    for (int y = 0; y < height; y += 16) for (int x = 0; x < width; x += 16) {
        JRECT rect{static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(std::min(x + 15, width - 1)),
                   static_cast<std::uint16_t>(y), static_cast<std::uint16_t>(std::min(y + 15, height - 1))};
        int i = 0;
        for (int by = rect.top; by <= rect.bottom; ++by) for (int bx = rect.left; bx <= rect.right; ++bx)
            for (int c = 0; c < 3; ++c) block[i++] = decodedRgb[(by * width + bx) * 3 + c];
        if (!output(jd, block, &rect)) return JDR_INTR;
        if (failureMode == 2) return JDR_INP;
        if (failureMode == 3) {
            rect.right = width;
            assert(output(jd, block, &rect) == 0);
            return JDR_INTR;
        }
    }
    return JDR_OK;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    std::ifstream file(argv[1], std::ios::binary);
    std::vector<unsigned char> jpeg((std::istreambuf_iterator<char>(file)), {});
    assert(!jpeg.empty());
    int w = 0, h = 0, channels = 0;
    auto *rgb = stbi_load_from_memory(jpeg.data(), static_cast<int>(jpeg.size()), &w, &h, &channels, 3);
    assert(rgb && w == width && h == height);
    decodedRgb.assign(rgb, rgb + w * h * 3);
    stbi_image_free(rgb);
    assert(liveBytes == 0);
    auto &images = gea::framework::graphics::ImageStore::instance();
    namespace pixel = gea::framework::graphics::pixel;
    for (failureMode = 0; failureMode <= 3; ++failureMode) {
        peakBytes = 0;
        const int id = images.decodeOpaque(jpeg.data(), static_cast<int>(jpeg.size()), -1);
        assert(id >= 0 && images.width(id) == width && images.height(id) == height);
        assert(images.currentAlpha(id) == nullptr);
        const auto *pixels = images.currentPixels(id);
        for (int i = 0; i < width * height; ++i)
            assert(pixels[i] == pixel::fromRgb888(decodedRgb[i * 3], decodedRgb[i * 3 + 1], decodedRgb[i * 3 + 2]));
        if (failureMode == 0) {
            assert(peakBytes == width * height * sizeof(pixel::native_t) + 8192);
            std::printf("ROM callback path: native=%zu peak=%zu, full colour %dx%d\n", liveBytes, peakBytes, w, h);
        }
        images.dispose(id);
        assert(liveBytes == 0 && allocations.empty());
    }
    assert(prepareCalls == 4 && decompCalls == 3);
#if GEA_EMBEDDED_ESP_JPEG
    failureMode = 0;
    for (espFailureMode = 0; espFailureMode <= 8; ++espFailureMode) {
        peakBytes = 0;
        const int romCallsBefore = prepareCalls;
        const int closeCallsBefore = espCloseCalls;
        const int id = images.decode(jpeg.data(), static_cast<int>(jpeg.size()), -1);
        assert(id >= 0 && images.width(id) == width && images.height(id) == height);
        assert(images.currentAlpha(id) == nullptr);
        const auto *pixels = images.currentPixels(id);
        for (int i = 0; i < width * height; ++i)
            assert(pixels[i] == pixel::fromRgb888(decodedRgb[i * 3], decodedRgb[i * 3 + 1], decodedRgb[i * 3 + 2]));
        assert(prepareCalls == romCallsBefore + (espFailureMode != 0));
        assert(espCloseCalls == closeCallsBefore + (espFailureMode != 1));
        if (espFailureMode == 0) {
            assert(peakBytes == width * height * sizeof(pixel::native_t));
            std::printf("SIMD API path: final native allocation only=%zu, panel endian=%d\n", peakBytes, GEA_EMBEDDED_PIXEL_PANEL_ENDIAN);
        }
        images.dispose(id);
        assert(liveBytes == 0 && allocations.empty());
    }
    std::puts("PASS: SIMD API direct RGB565, dimensions/alignment/endian, all error paths close/free and fall back to ROM");
#endif
    // Change the header and the mock MCU source together. No full-size
    // pixel allocation is allowed, even on the first frame.
    failureMode = 0;
#if GEA_EMBEDDED_ESP_JPEG
    espFailureMode = 0;
#endif
    namespace graphics = gea::framework::graphics;
    std::size_t sof = 0;
    while (sof + 9 < jpeg.size() && !(jpeg[sof] == 0xff && jpeg[sof + 1] == 0xc0)) ++sof;
    assert(sof + 9 < jpeg.size());
    auto load = [&] { return images.decodeDeferred(jpeg.data(), static_cast<int>(jpeg.size())); };
    const unsigned flat = imageCounter("flat"), retries = imageCounter("retries");
    const unsigned paged = imageCounter("paged"), failed = imageCounter("failed");
    const unsigned large = imageCounter("large"), initialAllocs = imageCounter("allocs");
    const int fast = load();
    const int before = prepareCalls;
    assert(images.source(fast).pixels && !images.source(fast).rows);
#if GEA_EMBEDDED_ESP_JPEG
    assert(prepareCalls == before);
#else
    assert(prepareCalls == before + 1);
#endif
    assert(imageCounter("flat") == flat + 1 && imageCounter("retries") == retries);
    assert(imageCounter("last_bytes") == width * height * sizeof(pixel::native_t));
    assert(imageCounter("allocs") > initialAllocs);
    images.dispose(fast);
    largestBlock = 32768;
    int id = load();
    largeBudget = 3;
    assert(!images.source(id));
    assert(imageCounter("retries") == retries + 1 && imageCounter("paged") == paged);
    assert(imageCounter("failed") == failed + 1);
    assert(liveBytes == 0);
    largeBudget = -1;
    assert(images.source(id).rows);
    images.dispose(id);
    assert(liveBytes == 0);
    int previous = -1;
    auto other = jpeg;
    for (int i = 0; i < 20; ++i) {
        width = 301 + (i * 43) % 110;
        height = i == 0 ? width : 341 + (i * 71) % 162;
        auto &src = i % 2 ? jpeg : other;
        src[sof + 5] = height >> 8;
        src[sof + 6] = height & 255;
        src[sof + 7] = width >> 8;
        src[sof + 8] = width & 255;
        id = images.decodeDeferred(src.data(), static_cast<int>(src.size()));
        assert(id >= 0 && images.retain(id));
        assert(images.source(id).rows);
        const auto view = images.source(id);
        assert(!view.pixels && !view.hasAlpha());
        for (int y = 0; y < height; ++y) {
            const auto row = view.row(y, width);
            for (int x = 0; x < width; ++x) {
                const auto *c = decodedRgb.data() + (y * width + x) * 3;
                assert(row.pixels[x] == pixel::fromRgb888(c[0], c[1], c[2]));
            }
        }
        if (width == height) {
            assert(images.rotate90(id));
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const auto *c = decodedRgb.data() + (x * width + width - 1 - y) * 3;
                    assert(view.row(y, width).pixels[x] == pixel::fromRgb888(c[0], c[1], c[2]));
                }
            }
        }
        if (previous >= 0) images.release(previous);
        images.dispose(id);
        images.releaseIdleDecodes();
        assert(images.idForPixels(view.identity()) == id);
        previous = id;
    }
    assert(imageCounter("flat") == flat + 1);
    assert(imageCounter("retries") == retries + 22 && imageCounter("paged") == paged + 21);
    assert(imageCounter("failed") == failed + 1 && imageCounter("large") == large + 22);
    assert(imageCounter("decode_us") >= imageCounter("large_us"));
    images.release(previous);
    const auto evicted = imageCounter("evicted");
    const int idle = load(), recent = load(), pinned = load();
    assert(images.source(idle).rows);
    images.releaseIdleDecodes();
    largestBlock = SIZE_MAX;
    assert(images.source(recent).pixels && images.retain(pinned) && images.source(pinned).pixels);
    images.releaseIdleDecodes();
    images.releaseIdleDecodes();
    assert(imageCounter("evicted") == evicted);
    const auto decoded = imageCounter("flat");
    capacity = liveBytes + 1400 * 1024;
    const auto probes = graphics::heapProbes;
    for (int i = 0; i < 16; ++i) images.releaseIdleDecodes();
    assert(graphics::heapProbes == probes + 1);
    largestBlock = 256 * 1024; // ample total free, but no large canvas block
    images.releaseIdleDecodes();
    assert(imageCounter("evicted") == evicted + 1);
    assert(images.source(recent).pixels && imageCounter("flat") == decoded);
    largestBlock = SIZE_MAX;
    capacity = 0;
    images.releaseIdleDecodes(); // recent was drawn, pinned is still referenced
    assert(imageCounter("evicted") == evicted + 1);
    images.releaseIdleDecodes();
    assert(imageCounter("evicted") == evicted + 2);
    assert(images.source(pinned).pixels && imageCounter("flat") == decoded);
    images.release(pinned);
    capacity = SIZE_MAX;
    assert(images.source(idle).pixels && imageCounter("flat") == decoded + 1);
    images.releaseIdleDecodes();
    capacity = liveBytes + 768 * 1024;
    assert(images.source(recent).pixels); // make room before materializing
    assert(imageCounter("evicted") == evicted + 3);
    images.dispose(idle);
    images.dispose(recent);
    images.dispose(pinned);
    std::puts("PASS: idle cache retains flat and paged stills, trims oldest first and protects live pixels");
    std::puts("PASS: image stats distinguish flat decodes, retries, failures, evictions and cache hits");
    assert(liveBytes == 0 && allocations.empty());
    images.disposeEverything();
    std::puts("PASS: 20 mixed-size images, 32 KiB maximum block, pixel equality, partial failure, retry and pinning");
    std::puts("PASS: native JPEG dimensions/colour/edge blocks, unsupported and interrupted decode fallback, no leaks");
}
