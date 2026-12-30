// SPDX-License-Identifier: Apache-2.0
#include "image.h"
#include "memory.h"
#include "pixel.h"
#include "gea_perf_config.h"

#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <limits>

#if defined(ESP_PLATFORM) || defined(GEA_TEST_IMAGE_PAGES)
#include <atomic>
#include <cstdio>
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#else
#include <chrono>
#endif
#define GEA_IMAGE_STATS 1
#endif

// Baseline JPEGs can stream from the S3 ROM decoder directly into native
// pixels. Keep unsupported JPEG variants on stb's general-purpose path.
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "esp_heap_caps.h"
#endif
#if !defined(GEA_EMBEDDED_ROM_TJPGD) && defined(ESP_PLATFORM) && defined(CONFIG_IDF_TARGET_ESP32S3)
#define GEA_EMBEDDED_ROM_TJPGD 1
#endif

// A linked esp_new_jpeg component supplies the S3 SIMD decoder. It writes
// straight to native RGB565; other pixel formats keep the ROM/stb paths.
#if !defined(GEA_EMBEDDED_ESP_JPEG) && defined(ESP_PLATFORM) && \
    GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565 && __has_include("esp_jpeg_dec.h")
#define GEA_EMBEDDED_ESP_JPEG 1
#endif
#if defined(GEA_EMBEDDED_ESP_JPEG) && GEA_EMBEDDED_ESP_JPEG && GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
#include "esp_jpeg_dec.h"
#endif

// The JPEG codec of the ESP32-P4 / ESP32-S31 decodes baseline JPEGs in hardware
// straight to native RGB565, in either byte order. Anything it refuses
// (progressive, odd sampling) falls through to the software decoders below.
#if !defined(GEA_EMBEDDED_HW_JPEG) && defined(ESP_PLATFORM) && GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565 && \
    __has_include("driver/jpeg_decode.h")
#include "soc/soc_caps.h"
#if defined(SOC_JPEG_DECODE_SUPPORTED) && SOC_JPEG_DECODE_SUPPORTED
#define GEA_EMBEDDED_HW_JPEG 1
#endif
#endif
#if defined(GEA_EMBEDDED_HW_JPEG) && GEA_EMBEDDED_HW_JPEG
#include "driver/jpeg_decode.h"
#include "esp_timer.h"
#include <atomic>
#include <cstdio>
#endif

// PNGs can stream through the S3 ROM's inflater straight into native pixels,
// so a decode needs the result plus ~45 KB rather than stb's whole inflated
// image and an RGBA copy (3.4 MB for an 800x480 picture).
#if !defined(GEA_EMBEDDED_ROM_PNG_STREAM) && defined(ESP_PLATFORM) && defined(CONFIG_IDF_TARGET_ESP32S3) && \
    __has_include("miniz.h")
#define GEA_EMBEDDED_ROM_PNG_STREAM 1
#endif
#if defined(GEA_EMBEDDED_ROM_PNG_STREAM) && GEA_EMBEDDED_ROM_PNG_STREAM
#include "miniz.h"
#endif

// Route stb_image's allocations through the framework allocator (PSRAM-first
// on embedded targets). Plain malloc would land on the tiny SRAM newlib heap
// on the rp2350 — where pico_malloc PANICS on failure — so decoding a large
// PNG killed the boot. Mirrors rasterized_font.cpp's STBTT_malloc routing.
namespace {
void *gea_stbi_malloc(std::size_t size)
{
	return gea::framework::memory::Allocator::allocatePreferSpiram(size, alignof(std::max_align_t));
}

void gea_stbi_free(void *ptr)
{
	if (ptr) gea::framework::memory::Allocator::free(ptr);
}

void *gea_stbi_realloc_sized(void *ptr, std::size_t oldSize, std::size_t newSize)
{
	void *next = gea_stbi_malloc(newSize);
	if (!next) return nullptr;
	if (ptr) {
		std::memcpy(next, ptr, oldSize < newSize ? oldSize : newSize);
		gea_stbi_free(ptr);
	}
	return next;
}
}  // namespace

#define STBI_MALLOC(sz) gea_stbi_malloc(sz)
#define STBI_REALLOC_SIZED(p, oldsz, newsz) gea_stbi_realloc_sized((p), (oldsz), (newsz))
#define STBI_FREE(p) gea_stbi_free(p)

#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_BMP
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_GIF
#define STBI_NO_FAILURE_STRINGS
#define STBI_NO_THREAD_LOCALS
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#if defined(__APPLE__) || defined(_WIN32) || (defined(__linux__) && !defined(ESP_PLATFORM))
#define GEA_HOST_SVG_IMAGES 1
#include "ui/svg_bitmap.h"
#define NANOSVG_IMPLEMENTATION
#include "vendor/nanosvg/nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "vendor/nanosvg/nanosvgrast.h"

namespace {
bool isSvgImage(const std::uint8_t *data, int length)
{
	std::string_view xml(reinterpret_cast<const char *>(data), length);
	if (xml.starts_with("\xef\xbb\xbf")) xml.remove_prefix(3);
	while (true) {
		const auto start = xml.find_first_not_of(" \t\n\r");
		if (start == xml.npos) return false;
		xml.remove_prefix(start);
		const bool declaration = xml.starts_with("<?");
		if (!declaration && !xml.starts_with("<!--")) break;
		const auto close = declaration ? std::string_view("?>") : std::string_view("-->");
		const auto end = xml.find(close);
		if (end == xml.npos) return false;
		xml.remove_prefix(end + close.size());
	}
	return xml.starts_with("<svg") && xml.size() > 4 &&
	       std::string_view(" \t\n\r>/").find(xml[4]) != xml.npos;
}

stbi_uc *rasterizeSvgImage(const std::uint8_t *data, int length, int &width, int &height)
{
	constexpr int maxPixels = 4 * 1024 * 1024;
	if (length > 1024 * 1024) return nullptr;
	std::string markup(reinterpret_cast<const char *>(data), length);
	namespace doc = gea::embedded::ui::svg::document;
	doc::Element root;
	if (doc::parse(markup, root) && doc::advanced(root)) {
		float vb[4]{};
		gea::embedded::ui::svg::parseNumberList(root.value("viewBox").c_str(), vb, 4);
		auto dimension = [](float n) { return n > 0 && n <= 8192 ? int(std::ceil(n)) : 0; };
		width = dimension(root.n("width", vb[2], vb[2]));
		height = dimension(root.n("height", vb[3], vb[3]));
		auto layer = doc::Renderer(width, height, doc::decodeBitmap).render(root);
		if (layer.empty()) return nullptr;
		auto *rgba = static_cast<stbi_uc *>(gea_stbi_malloc(layer.size() * 4));
		if (rgba) std::memcpy(rgba, layer.data(), layer.size() * 4);
		return rgba;
	}
	std::unique_ptr<NSVGimage, decltype(&nsvgDelete)> image(nsvgParse(markup.data(), "px", 96), nsvgDelete);
	if (!image || !(image->width > 0 && image->width <= 8192 &&
	               image->height > 0 && image->height <= 8192)) return nullptr;

	width = static_cast<int>(std::ceil(image->width));
	height = static_cast<int>(std::ceil(image->height));
	const int pixels = width * height;
	if (pixels > maxPixels) return nullptr;

	std::unique_ptr<NSVGrasterizer, decltype(&nsvgDeleteRasterizer)> rasterizer(
	    nsvgCreateRasterizer(), nsvgDeleteRasterizer);
	if (!rasterizer) return nullptr;

	auto *rgba = static_cast<stbi_uc *>(gea_stbi_malloc(static_cast<std::size_t>(pixels) * 4));
	if (!rgba) return nullptr;
	nsvgRasterize(rasterizer.get(), image.get(), 0, 0, 1, rgba, width, height, width * 4);
	return rgba;
}
} // namespace
#endif


#if defined(GEA_EMBEDDED_ROM_TJPGD) && GEA_EMBEDDED_ROM_TJPGD
// The ROM emits one RGB888 MCU at a time, not a full-frame RGB(A) buffer.
#if defined(CONFIG_IDF_TARGET_ESP32S3)
#include "esp32s3/rom/tjpgd.h"
#else
#include "esp32/rom/tjpgd.h"
#endif
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif
#endif

#include "AnimatedGIF.h"

#if GEA_EMBEDDED_SINGLE_THREAD_IMAGE_STORE
namespace gea::framework::graphics {
class ImageStoreLock {
public:
	explicit ImageStoreLock(ImageStoreMutex &) {}
};
}  // namespace gea::framework::graphics
#else
#include <mutex>
namespace gea::framework::graphics {
using ImageStoreLock = std::lock_guard<ImageStoreMutex>;
}  // namespace gea::framework::graphics
#endif

extern "C" {
int GIF_openRAM(GIFIMAGE *pGIF, uint8_t *pData, int iDataSize, GIF_DRAW_CALLBACK *pfnDraw);
void GIF_close(GIFIMAGE *pGIF);
void GIF_begin(GIFIMAGE *pGIF, int iEndian, unsigned char ucPaletteType);
void GIF_reset(GIFIMAGE *pGIF);
int GIF_playFrame(GIFIMAGE *pGIF, int *delayMilliseconds);
int GIF_getCanvasWidth(GIFIMAGE *pGIF);
int GIF_getCanvasHeight(GIFIMAGE *pGIF);
}

namespace gea::framework::graphics {

namespace {

class GifDrawTarget {
public:
	static GifDrawTarget &instance()
	{
		static GifDrawTarget target;
		return target;
	}

	void bind(pixel::native_t *pixels, int width)
	{
		pixels_ = pixels;
		width_ = width;
	}

	void clear()
	{
		pixels_ = nullptr;
		width_ = 0;
	}

	static void draw(GIFDRAW *draw)
	{
		instance().drawFrame(draw);
	}

private:
	void drawFrame(GIFDRAW *draw)
	{
		if (!pixels_) return;

		const int canvasY = draw->iY + draw->y;
		pixel::native_t *dst = pixels_ + canvasY * width_ + draw->iX;
		std::uint16_t *palette = draw->pPalette;
		std::uint8_t *src = draw->pPixels;
		const int width = draw->iWidth;

		// Palette entries are RGB565; convert once to the native pixel (identity on
		// RGB565 targets, so this stays byte-identical there).
		if (draw->ucHasTransparency) {
			const std::uint8_t transparent = draw->ucTransparent;
			for (int i = 0; i < width; i++) {
				const std::uint8_t index = src[i];
				if (index != transparent) dst[i] = pixel::toNative(palette[index]);
			}
			return;
		}

		for (int i = 0; i < width; i++) dst[i] = pixel::toNative(palette[src[i]]);
	}

	pixel::native_t *pixels_ = nullptr;
	int width_ = 0;
};

#if GEA_IMAGE_STATS
// Cumulative counters, sampled between frames without locking the decoder.
// Unsigned deltas tolerate wrap. No per-pixel or per-frame instrumentation.
struct ImageStats {
	std::atomic<unsigned> flat{0}, retries{0}, paged{0}, failed{0}, evicted{0};
	std::atomic<unsigned> allocations{0}, allocationUs{0}, decodeUs{0};
	std::atomic<unsigned> large{0}, largeUs{0}, lastBytes{0}, lastUs{0}, lastEndUs{0};
};
ImageStats stats;

unsigned imageTimeUs()
{
#ifdef ESP_PLATFORM
	return static_cast<unsigned>(esp_timer_get_time());
#else
	using namespace std::chrono;
	return static_cast<unsigned>(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
#endif
}

struct MeasureDecode {
	const ImageSlot &image;
	unsigned start = imageTimeUs();

	~MeasureDecode()
	{
		const unsigned end = imageTimeUs();
		const unsigned elapsed = end - start;
		stats.decodeUs.fetch_add(elapsed, std::memory_order_relaxed);
		if (image.storage) ++stats.paged;
		else if (image.pixels) ++stats.flat;
		else { ++stats.failed; return; }
		const auto bytes = std::size_t(image.width) * image.height * sizeof(pixel::native_t);
		if (bytes >= 128 * 1024) {
			stats.lastBytes = static_cast<unsigned>(bytes);
			stats.lastUs = elapsed;
			stats.lastEndUs = end;
			stats.largeUs.fetch_add(elapsed, std::memory_order_relaxed);
			++stats.large;
		}
	}
};
#endif

class ImageMemory {
public:
	template <typename T>
	static T *allocate(std::size_t count = 1)
	{
		// Cache-line alignment (128B covers the P4's largest L2 line config):
		// decoded pixel buffers are DMA sources for PPA blits, and alignment
		// keeps cache writeback/invalidate exact at the buffer edges. Cost: a
		// few bytes per allocation.
		constexpr std::size_t kDmaAlign = 128;
		const std::size_t align = alignof(T) > kDmaAlign ? alignof(T) : kDmaAlign;
#if GEA_IMAGE_STATS
		const unsigned start = imageTimeUs();
#endif
		auto *result = static_cast<T *>(memory::Allocator::allocatePreferSpiram(sizeof(T) * count, align));
#if GEA_IMAGE_STATS
		stats.allocationUs.fetch_add(imageTimeUs() - start, std::memory_order_relaxed);
		++stats.allocations;
#endif
		return result;
	}

	static void release(void *ptr)
	{
		memory::Allocator::free(ptr);
	}
};

}  // namespace

#if GEA_IMAGE_STATS
extern "C" int gea_image_stats(char *out, std::size_t capacity)
{
	return std::snprintf(out, capacity,
	    "flat=%u retries=%u paged=%u failed=%u evicted=%u allocs=%u alloc_us=%u decode_us=%u "
	    "large=%u large_us=%u last_bytes=%u last_us=%u last_end_us=%u",
	    stats.flat.load(), stats.retries.load(), stats.paged.load(), stats.failed.load(), stats.evicted.load(),
	    stats.allocations.load(), stats.allocationUs.load(), stats.decodeUs.load(), stats.large.load(),
	    stats.largeUs.load(), stats.lastBytes.load(), stats.lastUs.load(), stats.lastEndUs.load());
}
#endif

// Pages are only visited at allocation and disposal. Sampling indexes the
// row table directly, including when a filter straddles a page boundary.
struct ImagePage {
	pixel::native_t *pixels = nullptr;
	std::uint8_t *alpha = nullptr;
	int rows = 0;
	ImagePage *next = nullptr;
};

struct ImageStorage {
	ImagePage *head = nullptr;
	ImageRow *rows = nullptr;
	std::uint8_t *opaque = nullptr;

	void clear()
	{
		while (head) {
			auto *page = head;
			head = page->next;
			ImageMemory::release(page->pixels);
			ImageMemory::release(page->alpha);
			ImageMemory::release(page);
		}
		ImageMemory::release(rows);
		ImageMemory::release(opaque);
	}
};

namespace {
void releaseStorage(ImageSlot &image)
{
	if (!image.storage) return;
	image.storage->clear();
	ImageMemory::release(image.storage);
	image.storage = nullptr;
}

// Only output allocation failures warrant a different storage layout.
// Unsupported formats and corrupt input keep their normal codec handling.
constexpr int kImagePlaneUnavailable = -3;
struct PageWriter;
#if defined(CONFIG_IDF_TARGET_ESP32S3) || defined(GEA_TEST_IMAGE_PAGES)
#define GEA_IMAGE_PAGES 1
struct PageWriter {
	ImageStorage storage;
	ImagePage *current = nullptr;
	int firstRow = 0;

	~PageWriter() { storage.clear(); }

	bool publish(ImageSlot &image)
	{
		const auto w = image.width;
		storage.rows = ImageMemory::allocate<ImageRow>(image.height);
		if (!storage.rows) return false;
		bool hasAlpha = false;
		for (auto *p = storage.head; p; p = p->next) hasAlpha |= p->alpha != nullptr;
		int y = 0;
		for (auto *p = storage.head; p; p = p->next) {
			if (hasAlpha && !p->alpha && !storage.opaque) {
				storage.opaque = ImageMemory::allocate<std::uint8_t>(w);
				if (!storage.opaque) return false;
				std::memset(storage.opaque, 255, w);
			}
			for (int i = 0; i < p->rows; ++i) {
				const auto offset = std::size_t(i) * w;
				storage.rows[y++] = {p->pixels + offset, p->alpha ? p->alpha + offset : storage.opaque};
			}
		}
		auto *owner = ImageMemory::allocate<ImageStorage>();
		if (!owner) return false;
		image.storage = new (owner) ImageStorage(std::exchange(storage, ImageStorage{}));
		return true;
	}

	bool allocate(int width, int height)
	{
		const auto rowBytes = std::size_t(width) * sizeof(pixel::native_t);
		if (!rowBytes || rowBytes > 64 * 1024) return false;
		int rows = int(64 * 1024 / rowBytes);
		auto **tail = &storage.head;
		while (height > 0) {
			auto *storage = ImageMemory::allocate<ImagePage>();
			if (!storage) return false;
			auto *page = new (storage) ImagePage{};
			*tail = page;
			if (rows > height) rows = height;
			while (rows && !(page->pixels = ImageMemory::allocate<pixel::native_t>(std::size_t(rows) * width)))
				rows /= 2;
			if (!rows) return false;
			page->rows = rows;
			height -= rows;
			tail = &page->next;
		}
		current = storage.head;
		return true;
	}

	// PNG rows are sequential. A JPEG decoder revisits rows for the next MCU.
	ImagePage &at(int y)
	{
		if (y < firstRow) { current = storage.head; firstRow = 0; }
		while (y >= firstRow + current->rows) {
			firstRow += current->rows;
			current = current->next;
		}
		return *current;
	}
};
#endif

template <typename Decode>
int decodeStreaming(ImageSlot &image, bool allowPages, Decode decode)
{
	const int result = decode(nullptr);
#if GEA_IMAGE_PAGES
	if (allowPages && result == kImagePlaneUnavailable) {
		// The first attempt has released all buffers, including any pixels
		// decoded before the PNG's first translucent scanline.
		++stats.retries;
		PageWriter writer;
		if (decode(&writer) != 0 || !writer.publish(image)) return kImagePlaneUnavailable;
		image.frameCount = 1;
		return 0;
	}
#endif
	return result;
}

// Convert one decoded RGBA8888 source pixel to this target's native framebuffer
// pixel. RGB565 targets get the exact original truncating pack (byte-identical);
// full-colour targets keep all 8 bits per channel plus the source alpha; the
// grayscale targets take the luma level (0..15 GRAY4, 0..3 GRAY2 — native_t
// there is a gray LEVEL, not an RGB565 pack; routing through fromRgb888
// truncates a uint16 into the byte and produces garbage tones).
inline pixel::native_t rgbaToNative(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a)
{
#if GEA_PIXEL_FORMAT_IS_8888
	return pixel::packNative8(r, g, b, a);
#elif GEA_PIXEL_FORMAT_IS_GRAY4
	(void)a;
	return pixel::gray4FromRgb888(r, g, b);
#elif GEA_PIXEL_FORMAT_IS_GRAY2
	(void)a;
	return pixel::gray2FromRgb888(r, g, b);
#elif GEA_PIXEL_FORMAT_IS_GRAY1
	(void)a;
	return pixel::gray1FromRgb888(r, g, b);
#else
	(void)a;
	return pixel::fromRgb888(r, g, b);
#endif
}

// Decode RGBA8888 into the native pixel buffer, building a separate 8-bit alpha
// plane for the framebuffer blit path (unchanged across targets).
int convertRgbaToNative(const std::uint8_t *rgba, pixel::native_t *out, std::uint8_t **alphaOut,
                        int pixelCount, bool opaqueHint)
{
	std::uint8_t *alpha = nullptr;
	bool hasZero = false;

	for (int i = 0; i < pixelCount; i++) {
		const int off = i * 4;
		const std::uint8_t a = rgba[off + 3];
		out[i] = rgbaToNative(rgba[off], rgba[off + 1], rgba[off + 2], a);

		if (opaqueHint) {
			if (a == 0) {
				hasZero = true;
				if (!alpha) {
					alpha = ImageMemory::allocate<std::uint8_t>(static_cast<std::size_t>(pixelCount));
					if (!alpha) return -1;
					std::memset(alpha, 255, static_cast<std::size_t>(pixelCount));
				}
				alpha[i] = 0;
			}
		} else if (a != 255) {
			if (!alpha) {
				alpha = ImageMemory::allocate<std::uint8_t>(static_cast<std::size_t>(pixelCount));
				if (!alpha) return -1;
				std::memset(alpha, 255, static_cast<std::size_t>(pixelCount));
			}
			alpha[i] = a;
		}
	}

	if (opaqueHint && alpha && !hasZero) {
		ImageMemory::release(alpha);
		alpha = nullptr;
	}

	*alphaOut = alpha;
	return 0;
}

}  // namespace

ImageStore &ImageStore::instance()
{
	// Constructed in place and never destroyed: a program's globals can still
	// hold images when exit() runs the static destructors (a canvas app's
	// ImageData565 slots dispose themselves then), and a destroyed store would
	// lock a destroyed mutex -- std::system_error, terminate.
	GEA_EXT_BSS alignas(ImageStore) static unsigned char storage[sizeof(ImageStore)];
	static ImageStore *store = new (storage) ImageStore();
	return *store;
}

ImageSlot *ImageStore::slot(int id)
{
	if (id < 0 || id >= kImageMax || !used_[id]) return nullptr;
	return &images_[id];
}

const ImageSlot *ImageStore::slot(int id) const
{
	if (id < 0 || id >= kImageMax || !used_[id]) return nullptr;
	return &images_[id];
}

ImageFormat ImageStore::detectFormat(const std::uint8_t *data, int length) const
{
	if (!data || length < 4) return ImageFormat::Unknown;
	if (data[0] == 0xFF && data[1] == 0xD8) return ImageFormat::Jpeg;
	if (data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') return ImageFormat::Png;
	if (data[0] == 'G' && data[1] == 'I' && data[2] == 'F') return ImageFormat::Gif;
#if GEA_HOST_SVG_IMAGES
	if (isSvgImage(data, length)) return ImageFormat::Svg;
#endif
	return ImageFormat::Unknown;
}

int ImageStore::findFreeSlot(int preferredSlot) const
{
	if (preferredSlot >= 0 && preferredSlot < kImageMax && !used_[preferredSlot]) return preferredSlot;
	for (int i = 0; i < kImageMax; i++) {
		if (!used_[i]) return i;
	}
	return -1;
}

int ImageStore::decodeNextGifFrame(ImageSlot &image)
{
	auto *gif = static_cast<GIFIMAGE *>(image.gifDecoder);
	if (!gif) return -1;

	GifDrawTarget::instance().bind(image.pixels, image.width);

	int delay = 0;
	const int rc = GIF_playFrame(gif, &delay);

	GifDrawTarget::instance().clear();

	if (rc < 0) return -1;
	if (delay <= 0) delay = 100;
	image.currentDelayMs = delay;
	return rc;
}

int ImageStore::decodeGif(ImageSlot &image, const std::uint8_t *data, int length)
{
	auto *gifData = static_cast<std::uint8_t *>(ImageMemory::allocate<std::uint8_t>(static_cast<std::size_t>(length)));
	if (!gifData) return -1;
	std::memcpy(gifData, data, static_cast<std::size_t>(length));

	auto *gif = static_cast<GIFIMAGE *>(ImageMemory::allocate<GIFIMAGE>());
	if (!gif) {
		ImageMemory::release(gifData);
		return -1;
	}

	GIF_begin(gif, GEA_EMBEDDED_PIXEL_PANEL_ENDIAN ? BIG_ENDIAN_PIXELS : LITTLE_ENDIAN_PIXELS, GIF_PALETTE_RGB565);
	if (!GIF_openRAM(gif, gifData, length, GifDrawTarget::draw)) {
		ImageMemory::release(gif);
		ImageMemory::release(gifData);
		return -1;
	}

	const int width = GIF_getCanvasWidth(gif);
	const int height = GIF_getCanvasHeight(gif);
	if (width <= 0 || height <= 0) {
		GIF_close(gif);
		ImageMemory::release(gif);
		ImageMemory::release(gifData);
		return -1;
	}

	auto *pixels = ImageMemory::allocate<pixel::native_t>(static_cast<std::size_t>(width) * height);
	if (!pixels) {
		GIF_close(gif);
		ImageMemory::release(gif);
		ImageMemory::release(gifData);
		return -1;
	}
	std::memset(pixels, 0, static_cast<std::size_t>(width) * height * sizeof(pixel::native_t));

	image.width = width;
	image.height = height;
	image.pixels = pixels;
	image.ownsPixels = true;
	image.gifDecoder = gif;
	image.gifData = gifData;
	image.gifDataLength = length;
	image.loopCount = -1;
	image.playing = true;
	image.frameCount = 2;

	if (decodeNextGifFrame(image) >= 0) return 0;

	ImageMemory::release(pixels);
	GIF_close(gif);
	ImageMemory::release(gif);
	ImageMemory::release(gifData);
	image = ImageSlot{};
	return -1;
}

#if defined(GEA_EMBEDDED_HW_JPEG) && GEA_EMBEDDED_HW_JPEG
namespace {
// One decoder engine for the process, created on first use.
jpeg_decoder_handle_t hardwareJpegDecoder()
{
	static jpeg_decoder_handle_t engine = nullptr;
	static bool failed = false;
	if (!engine && !failed) {
		jpeg_decode_engine_cfg_t config{};
		config.timeout_ms = 500;
		if (jpeg_new_decoder_engine(&config, &engine) != ESP_OK) {
			engine = nullptr;
			failed = true;
		}
	}
	return engine;
}

int decodeJpegHardware(ImageSlot &image, const std::uint8_t *data, int length)
{
	static std::atomic<bool> busy{false};
	// One engine, one picture at a time; a concurrent load takes the software path.
	if (length <= 0 || busy.exchange(true)) return -1;
	struct Release {
		std::atomic<bool> &flag;
		~Release() { flag.store(false); }
	} release{busy};
	jpeg_decoder_handle_t engine = hardwareJpegDecoder();
	if (!engine) return -1;
	jpeg_decode_picture_info_t info{};
	if (jpeg_decoder_get_info(data, static_cast<std::uint32_t>(length), &info) != ESP_OK || !info.width || !info.height ||
	    info.width > 4096 || info.height > 4096)
		return -1;
	// The engine writes whole MCUs: the output is padded to the block grid of
	// the picture's chroma sampling.
	int padX = 8, padY = 8;
	if (info.sample_method == JPEG_DOWN_SAMPLING_YUV420) padX = padY = 16;
	else if (info.sample_method == JPEG_DOWN_SAMPLING_YUV422) padX = 16;
	const int width = static_cast<int>(info.width), height = static_cast<int>(info.height);
	const int outW = (width + padX - 1) / padX * padX, outH = (height + padY - 1) / padY * padY;
	const std::size_t outBytes = (static_cast<std::size_t>(outW) * outH * sizeof(pixel::native_t) + 127) & ~static_cast<std::size_t>(127);
	const std::int64_t started = esp_timer_get_time();
	// The engine reads its input by DMA: give it an aligned copy.
	auto *input = ImageMemory::allocate<std::uint8_t>((static_cast<std::size_t>(length) + 127) & ~static_cast<std::size_t>(127));
	auto *pixels = ImageMemory::allocate<pixel::native_t>(outBytes / sizeof(pixel::native_t));
	if (!input || !pixels) {
		ImageMemory::release(input);
		ImageMemory::release(pixels);
		return -1;
	}
	std::memcpy(input, data, static_cast<std::size_t>(length));
	jpeg_decode_cfg_t config{};
	config.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
#if GEA_EMBEDDED_PIXEL_PANEL_ENDIAN
	config.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_RGB;
#else
	config.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR;
#endif
	config.conv_std = JPEG_YUV_RGB_CONV_STD_BT601;
	std::uint32_t written = 0;
	const esp_err_t rc = jpeg_decoder_process(engine, &config, input, static_cast<std::uint32_t>(length),
	                                          reinterpret_cast<std::uint8_t *>(pixels), static_cast<std::uint32_t>(outBytes), &written);
	ImageMemory::release(input);
	if (rc != ESP_OK || written < static_cast<std::uint32_t>(outW) * outH * sizeof(pixel::native_t)) {
		ImageMemory::release(pixels);
		return -1;
	}
	// Drop the padding columns: rows move down to the visible width in place.
	if (outW != width)
		for (int y = 1; y < height; y++)
			std::memmove(pixels + static_cast<std::size_t>(y) * width, pixels + static_cast<std::size_t>(y) * outW,
			             static_cast<std::size_t>(width) * sizeof(pixel::native_t));
#if GEA_EMBEDDED_PERF
	std::printf("[jpeg-hw] %dx%d sampling=%d bytes=%d us=%lld\n", width, height, static_cast<int>(info.sample_method), length,
	            static_cast<long long>(esp_timer_get_time() - started));
#else
	(void)started;
#endif
	image.width = width;
	image.height = height;
	image.frameCount = 1;
	image.pixels = pixels;
	image.ownsPixels = true;
	image.alpha = nullptr;
	image.loopCount = 0;
	image.playing = false;
	return 0;
}
}  // namespace
#endif

#if defined(GEA_EMBEDDED_ESP_JPEG) && GEA_EMBEDDED_ESP_JPEG && GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
int ImageStore::decodeJpegEsp(ImageSlot &image, const std::uint8_t *data, int length)
{
#if GEA_EMBEDDED_PERF && defined(ESP_PLATFORM)
	static std::atomic<unsigned> sampleSequence{0};
	const bool measure = sampleSequence.fetch_add(1, std::memory_order_relaxed) % 10 == 0;
	const std::int64_t started = measure ? esp_timer_get_time() : 0;
#endif
	const auto result = [&](jpeg_error_t rc, const char *stage) {
#if GEA_EMBEDDED_PERF && defined(ESP_PLATFORM)
		if (measure) std::printf("[jpeg-esp] rc=%d stage=%s size=%dx%d total_us=%lld fallback=%s\n",
		                         static_cast<int>(rc), stage, image.width, image.height,
		                         static_cast<long long>(esp_timer_get_time() - started), rc == JPEG_ERR_OK ? "no" : "yes");
#else
		(void)stage;
#endif
		return rc == JPEG_ERR_OK ? 0 : -1;
	};
	struct Decoder {
		jpeg_dec_handle_t handle = nullptr;
		~Decoder() { if (handle) jpeg_dec_close(handle); }
	} decoder;
	jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
#if GEA_EMBEDDED_PIXEL_PANEL_ENDIAN
	config.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
#else
	config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
#endif
	// Plain whole-image decode supports arbitrary dimensions, including 410x502.
	// Block mode, rotation and resize have stricter alignment requirements.
	jpeg_error_t rc = jpeg_dec_open(&config, &decoder.handle);
	if (rc != JPEG_ERR_OK) return result(rc, "open");
	jpeg_dec_io_t io{};
	io.inbuf = const_cast<std::uint8_t *>(data);
	io.inbuf_len = length;
	jpeg_dec_header_info_t info{};
	rc = jpeg_dec_parse_header(decoder.handle, &io, &info);
	if (rc != JPEG_ERR_OK) return result(rc, "header");
	if (!info.width || !info.height || static_cast<std::size_t>(info.width) >
	    static_cast<std::size_t>(std::numeric_limits<int>::max()) / sizeof(pixel::native_t) / info.height)
		return result(JPEG_ERR_INVALID_PARAM, "dimensions");
	const std::size_t count = static_cast<std::size_t>(info.width) * info.height;
	const int byteCount = static_cast<int>(count * sizeof(pixel::native_t));
	int outputBytes = 0;
	rc = jpeg_dec_get_outbuf_len(decoder.handle, &outputBytes);
	if (rc != JPEG_ERR_OK) return result(rc, "buffer-size");
	if (outputBytes != byteCount) return result(JPEG_ERR_INVALID_PARAM, "buffer-size");
	auto *pixels = ImageMemory::allocate<pixel::native_t>(count);
	if (!pixels) return result(JPEG_ERR_NO_MEM, "allocation");
	io.outbuf = reinterpret_cast<std::uint8_t *>(pixels);
	rc = jpeg_dec_process(decoder.handle, &io);
	if (rc != JPEG_ERR_OK || io.out_size != byteCount) {
		ImageMemory::release(pixels);
		return result(rc == JPEG_ERR_OK ? JPEG_ERR_BAD_DATA : rc, "decode");
	}
	image.width = info.width;
	image.height = info.height;
	image.frameCount = 1;
	image.pixels = pixels;
	image.ownsPixels = true;
	image.alpha = nullptr;
	image.loopCount = 0;
	image.playing = false;
	return result(JPEG_ERR_OK, "decode");
}
#endif

#if defined(GEA_EMBEDDED_ROM_TJPGD) && GEA_EMBEDDED_ROM_TJPGD
namespace {
// Shared input+output context for one ROM-tjpgd session (jd->device carries it
// to both callbacks).
struct TjpgdCtx {
	const std::uint8_t *in;
	std::size_t len;
	std::size_t pos;
	pixel::native_t *out;
	int outW;
	int outH;
#if GEA_IMAGE_PAGES
	PageWriter *pages = nullptr;
#endif
};

// Stream bytes from the in-memory JPEG. A null buf means "skip nbyte".
UINT geaTjpgdInput(JDEC *jd, BYTE *buf, UINT nbyte)
{
	auto *c = static_cast<TjpgdCtx *>(jd->device);
	const std::size_t avail = c->len - c->pos;
	const std::size_t take = nbyte < avail ? nbyte : avail;
	if (buf) std::memcpy(buf, c->in + c->pos, take);
	c->pos += take;
	return static_cast<UINT>(take);
}

// Convert each MCU directly into the final image. Preserve colour and source
// dimensions: image loading must not silently resize a 502px-high video frame.
UINT geaTjpgdOutput(JDEC *jd, void *bitmap, JRECT *rect)
{
	auto *c = static_cast<TjpgdCtx *>(jd->device);
	if (!bitmap || rect->left > rect->right || rect->top > rect->bottom ||
	    rect->right >= c->outW || rect->bottom >= c->outH) return 0;
	const std::uint8_t *rgb = static_cast<const std::uint8_t *>(bitmap);
	for (int y = rect->top; y <= rect->bottom; y++) {
		const auto offset = static_cast<std::size_t>(y) * c->outW;
		auto *row = c->out ? c->out + offset : nullptr;
#if GEA_IMAGE_PAGES
		if (c->pages) {
			auto &page = c->pages->at(y);
			row = page.pixels + std::size_t(y - c->pages->firstRow) * c->outW;
		}
#endif
		for (int x = rect->left; x <= rect->right; x++) {
			const std::uint8_t r = rgb[0];
			const std::uint8_t g = rgb[1];
			const std::uint8_t b = rgb[2];
			rgb += 3;
			row[x] = rgbaToNative(r, g, b, 255);
		}
	}
	return 1;
}
}  // namespace

// Decode at the source dimensions with bounded scratch plus the native image.
static int streamJpeg(ImageSlot &image, const std::uint8_t *data, int length, PageWriter *pages)
{
	TjpgdCtx ctx{data, static_cast<std::size_t>(length), 0, nullptr, 0, 0};

	// Keep the frequently accessed Huffman/quant tables in internal memory when
	// available. Allocation is per decode and falls back to PSRAM under pressure.
	constexpr std::size_t poolSize = 8 * 1024;
	void *pool = nullptr;
#ifdef ESP_PLATFORM
	// MALLOC_CAP_DMA keeps it out of the S31/P4 LP RAM, slower than PSRAM.
	pool = heap_caps_malloc(poolSize, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
#endif
	if (!pool) pool = memory::Allocator::allocatePreferSpiram(poolSize, alignof(std::max_align_t));
	if (!pool) return -1;
	JDEC jd{};
	const JRESULT prepareRc = jd_prepare(&jd, geaTjpgdInput, pool, poolSize, &ctx);
	if (prepareRc != JDR_OK) {
		memory::Allocator::free(pool);
		return -1;
	}
	if (jd.width == 0 || jd.height == 0 ||
	    jd.width > static_cast<UINT>(std::numeric_limits<int>::max()) ||
	    jd.height > static_cast<UINT>(std::numeric_limits<int>::max()) ||
	    static_cast<std::size_t>(jd.width) > std::numeric_limits<std::size_t>::max() / sizeof(pixel::native_t) / jd.height) {
		memory::Allocator::free(pool);
		return -1;
	}
	ctx.outW = static_cast<int>(jd.width);
	ctx.outH = static_cast<int>(jd.height);
	auto *px = pages ? nullptr : ImageMemory::allocate<pixel::native_t>(static_cast<std::size_t>(ctx.outW) * ctx.outH);
#if GEA_IMAGE_PAGES
	ctx.pages = pages;
	if (pages && (ctx.outW != image.width || ctx.outH != image.height || !pages->allocate(ctx.outW, ctx.outH))) {
		memory::Allocator::free(pool);
		return -1;
	}
#endif
	if (!px && !pages) {
		memory::Allocator::free(pool);
		image.width = ctx.outW;
		image.height = ctx.outH;
		return kImagePlaneUnavailable;
	}
	ctx.out = px;
	const JRESULT rc = jd_decomp(&jd, geaTjpgdOutput, 0);
	memory::Allocator::free(pool);
	if (rc != JDR_OK) {
		ImageMemory::release(px);
		return -1;
	}
	if (pages) return 0;
	image.width = ctx.outW;
	image.height = ctx.outH;
	image.frameCount = 1;
	image.pixels = px;
	image.ownsPixels = true;
	image.alpha = nullptr;
	image.loopCount = 0;
	image.playing = false;
	return 0;
}
#endif

#if defined(GEA_EMBEDDED_ROM_PNG_STREAM) && GEA_EMBEDDED_ROM_PNG_STREAM
namespace {

// Streaming PNG decode: the IDAT stream inflates through a 32 KB wrapping
// window, each scanline is unfiltered against the previous one as it
// completes and converted straight to native pixels. Peak memory is the
// result (plus an alpha plane when the image has transparency), two
// scanlines, the window and the inflater -- not the whole inflated image
// and an RGBA copy, which is what stb holds. Handles what assets are made
// of: 8-bit, non-interlaced gray, RGB, palette, gray+alpha and RGBA.
// Anything else returns kPngUnsupported and stays on stb.
constexpr int kPngUnsupported = -2;

std::uint32_t pngU32(const std::uint8_t *p)
{
	return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
}

struct PngStream {
	int width = 0;
	int height = 0;
	int colorType = 0;
	int channels = 0;
	std::size_t stride = 0;  // bytes per scanline, filter byte excluded
	std::uint8_t palette[256][4] = {};
	bool opaqueHint = false;
	pixel::native_t *pixels = nullptr;
	std::uint8_t *alpha = nullptr;
	PageWriter *pages = nullptr;
	bool hasZero = false;
	bool alphaAllocationFailed = false;
	std::uint8_t *prev = nullptr;
	std::uint8_t *cur = nullptr;  // filter byte + stride
	std::size_t filled = 0;
	int row = 0;
	bool failed = false;

	void emitPixel(int index, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a)
	{
		pixels[index] = rgbaToNative(r, g, b, a);
		// Same alpha plane convertRgbaToNative builds: opaque-hinted images
		// keep only fully transparent pixels, others every non-255 value.
		const bool keep = opaqueHint ? a == 0 : a != 255;
		if (!keep) {
			if (alpha) alpha[index] = 255;
			return;
		}
		if (a == 0) hasZero = true;
		if (!alpha) {
			int rows = height;
#if GEA_IMAGE_PAGES
			if (pages) rows = pages->current->rows;
#endif
			const std::size_t count = static_cast<std::size_t>(width) * rows;
			alpha = ImageMemory::allocate<std::uint8_t>(count);
			if (!alpha) {
				alphaAllocationFailed = true;
				failed = true;
				return;
			}
			std::memset(alpha, 255, count);
		}
		alpha[index] = opaqueHint ? 0 : a;
	}

	void finishRow()
	{
		const int bpp = channels;
		const std::uint8_t filter = cur[0];
		std::uint8_t *line = cur + 1;
		const std::uint8_t *up = prev + 1;
		// The prediction mode is constant across the whole scanline. The
		// first pixel has a zero left neighbour. Unsigned byte stores
		// provide PNG's modulo-256 reconstruction.
		switch (filter) {
		case 0: break;
		case 1:
			for (std::size_t i = bpp; i < stride; ++i) line[i] += line[i - bpp];
			break;
		case 2:
			for (std::size_t i = 0; i < stride; ++i) line[i] += up[i];
			break;
		case 3:
			for (int i = 0; i < bpp; ++i) line[i] += up[i] >> 1;
			for (std::size_t i = bpp; i < stride; ++i) line[i] += (line[i - bpp] + up[i]) >> 1;
			break;
		case 4:
			for (int i = 0; i < bpp; ++i) line[i] += up[i];
			for (std::size_t i = bpp; i < stride; ++i) {
				const int left = line[i - bpp], above = up[i], corner = up[i - bpp];
				const int p = left + above - corner;
				const int pa = p > left ? p - left : left - p;
				const int pb = p > above ? p - above : above - p;
				const int pc = p > corner ? p - corner : corner - p;
				line[i] += (pa <= pb && pa <= pc) ? left : (pb <= pc ? above : corner);
			}
			break;
		default: failed = true; return;
		}
		int base = row * width;
#if GEA_IMAGE_PAGES
		if (pages) {
			auto &page = pages->at(row);
			pixels = page.pixels;
			alpha = page.alpha;
			base = (row - pages->firstRow) * width;
		}
#endif
		if (colorType == 2) {
			auto *dst = pixels + base;
			for (int x = 0; x < width; ++x) {
				const auto *rgb = line + 3 * x;
				dst[x] = rgbaToNative(rgb[0], rgb[1], rgb[2], 255);
			}
		} else {
			for (int x = 0; x < width && !failed; x++) {
				const std::uint8_t *px = line + static_cast<std::size_t>(x) * channels;
				switch (colorType) {
				case 0: emitPixel(base + x, px[0], px[0], px[0], 255); break;
				case 3: {
					const std::uint8_t *e = palette[px[0]];
					emitPixel(base + x, e[0], e[1], e[2], e[3]);
					break;
				}
				case 4: emitPixel(base + x, px[0], px[0], px[0], px[1]); break;
				default: emitPixel(base + x, px[0], px[1], px[2], px[3]); break;
				}
			}
		}
#if GEA_IMAGE_PAGES
		if (pages) pages->current->alpha = alpha;
#endif
		std::uint8_t *swap = prev;
		prev = cur;
		cur = swap;
		filled = 0;
		row++;
	}

	void consume(const std::uint8_t *bytes, std::size_t count)
	{
		while (count > 0 && row < height && !failed) {
			const std::size_t need = stride + 1 - filled;
			const std::size_t take = count < need ? count : need;
			std::memcpy(cur + filled, bytes, take);
			filled += take;
			bytes += take;
			count -= take;
			if (filled == stride + 1) finishRow();
		}
	}
};

// Offset of the next IDAT chunk at or after `pos`, or -1.
long nextIdat(const std::uint8_t *data, int length, long pos)
{
	while (pos + 12 <= length) {
		const std::uint32_t size = pngU32(data + pos);
		if (size > static_cast<std::uint32_t>(length) || pos + 12 + static_cast<long>(size) > length) return -1;
		if (std::memcmp(data + pos + 4, "IDAT", 4) == 0) return pos;
		if (std::memcmp(data + pos + 4, "IEND", 4) == 0) return -1;
		pos += 12 + static_cast<long>(size);
	}
	return -1;
}

int decodePngStreaming(ImageSlot &image, const std::uint8_t *data, int length, bool opaqueHint, PageWriter *pages = nullptr)
{
	static const std::uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
	if (length < 33 || std::memcmp(data, kSignature, 8) != 0 || std::memcmp(data + 12, "IHDR", 4) != 0) return kPngUnsupported;
	const std::uint32_t width = pngU32(data + 16);
	const std::uint32_t height = pngU32(data + 20);
	const int depth = data[24];
	const int colorType = data[25];
	const int interlace = data[28];
	int channels = 0;
	switch (colorType) {
	case 0: channels = 1; break;
	case 2: channels = 3; break;
	case 3: channels = 1; break;
	case 4: channels = 2; break;
	case 6: channels = 4; break;
	default: return kPngUnsupported;
	}
	if (depth != 8 || interlace != 0 || width == 0 || height == 0 || width > 16384 || height > 16384) return kPngUnsupported;

	PngStream png;
	png.width = static_cast<int>(width);
	png.height = static_cast<int>(height);
	png.colorType = colorType;
	png.channels = channels;
	png.stride = static_cast<std::size_t>(width) * channels;
	png.opaqueHint = opaqueHint;

	// Palette and tRNS precede the image data.
	bool havePalette = false;
	for (long pos = 33; pos + 12 <= length;) {
		const std::uint32_t size = pngU32(data + pos);
		if (pos + 12 + static_cast<long>(size) > length) return kPngUnsupported;
		const std::uint8_t *body = data + pos + 8;
		if (std::memcmp(data + pos + 4, "IDAT", 4) == 0 || std::memcmp(data + pos + 4, "IEND", 4) == 0) break;
		if (std::memcmp(data + pos + 4, "PLTE", 4) == 0) {
			for (std::uint32_t i = 0; i < size / 3 && i < 256; i++) {
				png.palette[i][0] = body[i * 3];
				png.palette[i][1] = body[i * 3 + 1];
				png.palette[i][2] = body[i * 3 + 2];
				png.palette[i][3] = 255;
			}
			havePalette = true;
		} else if (std::memcmp(data + pos + 4, "tRNS", 4) == 0) {
			// Colour-key transparency on gray/RGB is rare in assets; leave it to stb.
			if (colorType != 3) return kPngUnsupported;
			for (std::uint32_t i = 0; i < size && i < 256; i++) png.palette[i][3] = body[i];
		}
		pos += 12 + static_cast<long>(size);
	}
	if (colorType == 3 && !havePalette) return kPngUnsupported;
	long idat = nextIdat(data, length, 33);
	if (idat < 0) return kPngUnsupported;

	const std::size_t pixelCount = static_cast<std::size_t>(width) * height;
	if (!pages) {
		image.width = png.width;
		image.height = png.height;
		png.pixels = ImageMemory::allocate<pixel::native_t>(pixelCount);
		if (!png.pixels) return kImagePlaneUnavailable;
	}
#if GEA_IMAGE_PAGES
	if (pages) {
		if (png.width != image.width || png.height != image.height || !pages->allocate(png.width, png.height)) return -1;
		png.pages = pages;
	}
#endif
	png.prev = ImageMemory::allocate<std::uint8_t>(png.stride + 1);
	png.cur = ImageMemory::allocate<std::uint8_t>(png.stride + 1);
	auto *inflator = ImageMemory::allocate<tinfl_decompressor>();
	auto *window = ImageMemory::allocate<std::uint8_t>(TINFL_LZ_DICT_SIZE);
	auto cleanup = [&](bool keepResult) {
		ImageMemory::release(png.prev);
		ImageMemory::release(png.cur);
		ImageMemory::release(inflator);
		ImageMemory::release(window);
		if (!pages && !keepResult) {
			ImageMemory::release(png.pixels);
			ImageMemory::release(png.alpha);
		}
	};
	if (!png.prev || !png.cur || !inflator || !window) {
		cleanup(false);
		return -1;
	}
	std::memset(png.prev, 0, png.stride + 1);
	tinfl_init(inflator);

	std::size_t windowOffset = 0;
	const std::uint8_t *in = data + idat + 8;
	std::size_t inLeft = pngU32(data + idat);
	long following = nextIdat(data, length, idat + 12 + static_cast<long>(inLeft));
	tinfl_status status = TINFL_STATUS_NEEDS_MORE_INPUT;
	while (!png.failed) {
		std::size_t inSize = inLeft;
		std::size_t outSize = TINFL_LZ_DICT_SIZE - windowOffset;
		const mz_uint32 flags = TINFL_FLAG_PARSE_ZLIB_HEADER | (following >= 0 ? TINFL_FLAG_HAS_MORE_INPUT : 0);
		status = tinfl_decompress(inflator, in, &inSize, window, window + windowOffset, &outSize, flags);
		in += inSize;
		inLeft -= inSize;
		png.consume(window + windowOffset, outSize);
		windowOffset = (windowOffset + outSize) & (TINFL_LZ_DICT_SIZE - 1);
		if (status == TINFL_STATUS_DONE || png.row >= png.height) break;
		if (status < 0) break;
		if (status == TINFL_STATUS_NEEDS_MORE_INPUT && inLeft == 0) {
			if (following < 0) break;
			idat = following;
			in = data + idat + 8;
			inLeft = pngU32(data + idat);
			following = nextIdat(data, length, idat + 12 + static_cast<long>(inLeft));
		}
	}
	if (png.failed || png.row < png.height) {
		cleanup(false);
		return png.alphaAllocationFailed ? kImagePlaneUnavailable : -1;
	}
	if (pages) { cleanup(true); return 0; }
	if (opaqueHint && png.alpha && !png.hasZero) {
		ImageMemory::release(png.alpha);
		png.alpha = nullptr;
	}
	cleanup(true);
	image.width = png.width;
	image.height = png.height;
	image.frameCount = 1;
	image.pixels = png.pixels;
	image.ownsPixels = true;
	image.alpha = png.alpha;
	image.loopCount = 0;
	image.playing = false;
	return 0;
}

}  // namespace
#endif

int ImageStore::decodeStatic(ImageSlot &image, const std::uint8_t *data, int length, bool opaqueHint, bool allowPages)
{
#if GEA_IMAGE_STATS
	MeasureDecode measure{image};
#endif
	int width = 0;
	int height = 0;
	int components = 0;

	// Preserve accelerated whole-image decoding when its allocation fits.
	// A fragmented heap falls through to the streaming page writer.
#if defined(GEA_EMBEDDED_HW_JPEG) && GEA_EMBEDDED_HW_JPEG
	if (detectFormat(data, length) == ImageFormat::Jpeg) {
		if (decodeJpegHardware(image, data, length) == 0) return 0;
	}
#endif
#if defined(GEA_EMBEDDED_ESP_JPEG) && GEA_EMBEDDED_ESP_JPEG && GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
	if (detectFormat(data, length) == ImageFormat::Jpeg) {
		if (decodeJpegEsp(image, data, length) == 0) return 0;
	}
#endif

	// "GTHM": raw 8-bit grayscale thumbnail with a fixed 8-byte header
	// (magic, u16le width, u16le height), written by app-side thumbnailers
	// (e-reader library covers). Decodes straight to native pixels — no codec.
	if (length >= 8 && data[0] == 'G' && data[1] == 'T' && data[2] == 'H' && data[3] == 'M') {
		const int tw = data[4] | (data[5] << 8);
		const int th = data[6] | (data[7] << 8);
		if (tw <= 0 || th <= 0 || length < 8 + tw * th) return -1;
		auto *px = ImageMemory::allocate<pixel::native_t>(static_cast<std::size_t>(tw) * th);
		if (!px) return -1;
		const std::uint8_t *gray = data + 8;
		const int count = tw * th;
		for (int i = 0; i < count; i++) px[i] = rgbaToNative(gray[i], gray[i], gray[i], 255);
		image.width = tw;
		image.height = th;
		image.frameCount = 1;
		image.pixels = px;
		image.ownsPixels = true;
		image.alpha = nullptr;
		image.loopCount = 0;
		image.playing = false;
		return 0;
	}

	// "GRGA": raw 8-bit RGBA with the same 8-byte header (magic, u16le width,
	// u16le height), for images prepared once at their drawn size (Home's icons,
	// sized and rounded when an app is installed). No codec, and no alpha plane
	// when every pixel is opaque.
	if (length >= 8 && data[0] == 'G' && data[1] == 'R' && data[2] == 'G' && data[3] == 'A') {
		const int tw = data[4] | (data[5] << 8);
		const int th = data[6] | (data[7] << 8);
		const long long count = static_cast<long long>(tw) * th;
		if (tw <= 0 || th <= 0 || length < 8 + count * 4) return -1;
		const std::uint8_t *rgba = data + 8;
		bool opaque = true;
		for (long long i = 0; i < count && opaque; i++) opaque = rgba[i * 4 + 3] == 255;
		auto *px = ImageMemory::allocate<pixel::native_t>(static_cast<std::size_t>(count));
		std::uint8_t *alpha = opaque ? nullptr : ImageMemory::allocate<std::uint8_t>(static_cast<std::size_t>(count));
		if (!px || (!opaque && !alpha)) {
			ImageMemory::release(px);
			ImageMemory::release(alpha);
			return -1;
		}
		for (long long i = 0; i < count; i++) {
			const std::uint8_t *p = rgba + i * 4;
			px[i] = rgbaToNative(p[0], p[1], p[2], 255);
			if (alpha) alpha[i] = p[3];
		}
		image.width = tw;
		image.height = th;
		image.frameCount = 1;
		image.pixels = px;
		image.ownsPixels = true;
		image.alpha = alpha;
		image.loopCount = 0;
		image.playing = false;
		return 0;
	}

#if defined(GEA_EMBEDDED_ROM_TJPGD) && GEA_EMBEDDED_ROM_TJPGD
	// JPEG has no alpha; both loadBytes and loadBytesOpaque can use the native
	// streaming path. Unsupported encodings (e.g. progressive) fall back to stb.
	if (detectFormat(data, length) == ImageFormat::Jpeg) {
		const int rc = decodeStreaming(image, allowPages, [&](PageWriter *pages) {
			return streamJpeg(image, data, length, pages);
		});
		if (rc == 0 || rc == kImagePlaneUnavailable) return rc;
	}
#endif

#if (defined(GEA_EMBEDDED_DISPLAY_MONOCHROME) && GEA_EMBEDDED_DISPLAY_MONOCHROME) || \
    (defined(GEA_EMBEDDED_IMAGE_GRAYSCALE_DECODE) && GEA_EMBEDDED_IMAGE_GRAYSCALE_DECODE)
	// Grayscale panel (1-bit e-paper OR 16-level e-paper like M5Paper) + a LARGE
	// image (a full-page cover / photo): decode to a single grayscale channel
	// (1 B/px) instead of RGBA (4 B/px). The panel shows no color so this is
	// visually identical, and it cuts the decode transient 4× — a 525×735 cover
	// drops from a 1.5 MB RGBA buffer to 386 KB, which fits the device's ~1.7 MB
	// free PSRAM (the RGBA path OOM-aborted a bystander `new`, or failed soft to a
	// blank image). Gated on size (grayscale drops the alpha plane) so small
	// transparent icons keep the full RGBA path; only the memory-heavy images
	// take the grayscale route.
	{
		int infoW = 0, infoH = 0, infoC = 0;
		if (stbi_info_from_memory(data, length, &infoW, &infoH, &infoC) && static_cast<long long>(infoW) * infoH > 200000) {
			stbi_uc *gray = stbi_load_from_memory(data, length, &width, &height, &components, 1);
			if (!gray) return -1;
			// Box-downsample large covers so the RESIDENT native buffer (and the
			// transient during conversion) stays small. On the ~1.7 MB-free device
			// a full-res 525×735 native buffer (771 KB) added to the still-held
			// grayscale (386 KB) and compressed file (~450 KB) buffers overflowed
			// the heap → the native allocation failed and the decode returned -1
			// (a blank cover). Halving each axis while the source stays over the
			// panel's short side (540) cuts the native buffer 4× (→ ~190 KB); a
			// grayscale e-paper contain-fitting the result shows no visible loss.
			int factor = 1;
			while ((width / factor > 480 || height / factor > 480) && factor < 8) factor *= 2;
			const int outW = width / factor;
			const int outH = height / factor;
			const int outPixelCount = outW * outH;
			auto *grayPixels = ImageMemory::allocate<pixel::native_t>(static_cast<std::size_t>(outPixelCount));
			if (!grayPixels) {
				stbi_image_free(gray);
				return -1;
			}
			for (int oy = 0; oy < outH; oy++) {
				for (int ox = 0; ox < outW; ox++) {
					// Average the factor×factor source block for a clean downscale.
					int sum = 0;
					for (int by = 0; by < factor; by++) {
						const std::uint8_t *row = gray + static_cast<std::size_t>(oy * factor + by) * width + ox * factor;
						for (int bx = 0; bx < factor; bx++) sum += row[bx];
					}
					const std::uint8_t g = static_cast<std::uint8_t>(sum / (factor * factor));
					grayPixels[oy * outW + ox] = rgbaToNative(g, g, g, 255);
				}
			}
			stbi_image_free(gray);
			image.width = outW;
			image.height = outH;
			image.frameCount = 1;
			image.pixels = grayPixels;
			image.ownsPixels = true;
			image.alpha = nullptr;
			image.loopCount = 0;
			image.playing = false;
			return 0;
		}
	}
#endif

#if defined(GEA_EMBEDDED_ROM_PNG_STREAM) && GEA_EMBEDDED_ROM_PNG_STREAM
	if (detectFormat(data, length) == ImageFormat::Png) {
		const int rc = decodeStreaming(image, allowPages, [&](PageWriter *pages) {
			return decodePngStreaming(image, data, length, opaqueHint, pages);
		});
		if (rc != kPngUnsupported) return rc;
	}
#endif

	stbi_uc *rgba =
#if GEA_HOST_SVG_IMAGES
	    image.format == ImageFormat::Svg ? rasterizeSvgImage(data, length, width, height) :
#endif
	    stbi_load_from_memory(data, length, &width, &height, &components, 4);
	if (!rgba) return -1;

	const int pixelCount = width * height;
	auto *pixels = ImageMemory::allocate<pixel::native_t>(static_cast<std::size_t>(pixelCount));
	if (!pixels) {
		stbi_image_free(rgba);
		return -1;
	}

	// Decode straight into the native pixel: RGB565 targets get the 565 copy
	// (byte-identical to before), full-colour targets keep the 8-bit channels +
	// source alpha — no separate retained RGBA8888 buffer, no dual-path.
	std::uint8_t *alpha = nullptr;
	if (convertRgbaToNative(rgba, pixels, &alpha, pixelCount, opaqueHint) < 0) {
		ImageMemory::release(pixels);
		stbi_image_free(rgba);
		return -1;
	}
	stbi_image_free(rgba);

	image.width = width;
	image.height = height;
	image.frameCount = 1;
	image.pixels = pixels;
	image.ownsPixels = true;
	image.alpha = alpha;
	image.loopCount = 0;
	image.playing = false;
	return 0;
}

int ImageStore::decodeWithHint(const std::uint8_t *data, int length, int preferredSlot, bool opaqueHint)
{
	if (!data || length <= 0) return -1;

	// Reserve the slot under the lock, decode without it: the async tile
	// loader decodes on the second core while the frame task allocates and
	// disposes other slots. The reserved id isn't visible to the app until the
	// loader delivers it, so nothing reads the slot mid-decode.
	int id = -1;
	{
		ImageStoreLock lock(slotMutex_);
		id = findFreeSlot(preferredSlot);
		if (id < 0) return -1;
		if (used_[id]) disposeLocked(id);
		images_[id] = ImageSlot{};
		used_[id] = true;
	}

	ImageSlot &image = images_[id];
	image.format = detectFormat(data, length);

	int rc = image.format == ImageFormat::Gif ? decodeGif(image, data, length)
	                                         : decodeStatic(image, data, length, opaqueHint, true);
	if (rc < 0) {
		ImageStoreLock lock(slotMutex_);
		disposeLocked(id);
		return -1;
	}

	image.currentFrame = 0;
	image.elapsedMs = 0;
	return id;
}

#if defined(CONFIG_IDF_TARGET_ESP32S3) && GEA_EMBEDDED_DISPLAY_LAYER_CACHE && GEA_EMBEDDED_PIXEL_PANEL_ENDIAN && GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
extern "C" const unsigned short *gea_embedded_rgb565(const unsigned char *, unsigned long, int, int) __attribute__((weak));
#endif

int ImageStore::decodeDeferred(const std::uint8_t *data, int length, int preferredSlot)
{
	if (!data || length <= 0) return -1;
	// Animated content needs its decoder state up-front; only defer stills.
	if (detectFormat(data, length) == ImageFormat::Gif) return decode(data, length, preferredSlot);

	int width = 0;
	int height = 0;
	int components = 0;
	if (!stbi_info_from_memory(data, length, &width, &height, &components)) {
		return decode(data, length, preferredSlot);
	}

	int id = -1;
	{
		ImageStoreLock lock(slotMutex_);
		id = findFreeSlot(preferredSlot);
		if (id < 0) return -1;
		if (used_[id]) disposeLocked(id);
		images_[id] = ImageSlot{};
		used_[id] = true;
	}
	ImageSlot &image = images_[id];
	image.format = detectFormat(data, length);
	image.width = width;
	image.height = height;
	image.frameCount = 1;
	image.deferredData = data;
	image.deferredLength = length;
	image.deferredOpaque = components == 1 || components == 3;
	return id;
}

bool ImageStore::materializeOneDeferred()
{
	for (int i = 0; i < kImageMax; i++) {
		if (used_[i] && images_[i].deferredData) {
			materializeDeferred(i, true);
			return true;
		}
	}
	return false;
}

#if defined(ESP_PLATFORM) || defined(GEA_TEST_IMAGE_CACHE)
// Private to the singleton, protected by slotMutex_. Keep cache policy out of
// the ImageSlot layout shared with installed applications.
static std::uint16_t idleFrames[kImageMax]{};
#endif

void ImageStore::materializeDeferred(int id, bool allowPages) const
{
	auto *self = const_cast<ImageStore *>(this);
	ImageSlot *image = self->slot(id);
	// sourceData without pixels: another thread is decoding it right now (it
	// holds the lock until the pixels are in). The renderer draws a frame on
	// both cores, so the second core to reach a fresh image used to return
	// here and draw it blank; a frame carried forward by a scroll or a slide
	// then kept the hole.
	if (!image || (!image->deferredData && (image->pixels || image->storage || !image->sourceData))) return;
	ImageStoreLock lock(self->slotMutex_);
	if (!image->deferredData) return;  // decoded by the thread we waited for
	const std::uint8_t *data = image->deferredData;
	const int length = image->deferredLength;
	const bool opaque = image->deferredOpaque;
	image->deferredData = nullptr;
	image->deferredLength = 0;
	image->deferredOpaque = false;
	image->sourceData = data;
	image->sourceLength = length;
	image->sourceOpaque = opaque;
#if defined(ESP_PLATFORM) || defined(GEA_TEST_IMAGE_CACHE)
	idleFrames[id] = 0;
	const auto incoming = std::size_t(image->width) * image->height * (sizeof(pixel::native_t) + !opaque);
	self->trimIdleLocked(incoming);
#endif
#if defined(CONFIG_IDF_TARGET_ESP32S3) && GEA_EMBEDDED_DISPLAY_LAYER_CACHE && GEA_EMBEDDED_PIXEL_PANEL_ENDIAN && GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
	if (gea_embedded_rgb565) {
		if (auto *panel = gea_embedded_rgb565(data, length, image->width, image->height)) {
			// Two crossfade sources read on every frame contend for flash with
			// instruction fetches. Stage active images under the normal idle
			// decode policy and fall back to the mapped copy under pressure.
			const auto count = std::size_t(image->width) * image->height;
			const auto bytes = count * sizeof(pixel::native_t);
			if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > bytes + 1536 * 1024) {
				if (auto *pixels = ImageMemory::allocate<pixel::native_t>(count)) {
					std::memcpy(pixels, panel, bytes);
					image->pixels = pixels;
					image->ownsPixels = true;
					return;
				}
			}
			image->pixels = const_cast<pixel::native_t *>(panel);
			image->ownsPixels = false;
			return;
		}
	}
#endif
	if (self->decodeStatic(*image, data, length, opaque, allowPages) == 0) return;
	// Out of memory, most likely: keep the bytes so a later draw tries again,
	// instead of leaving the image blank until the program ends.
	image->pixels = nullptr;
	image->alpha = nullptr;
	image->ownsPixels = false;
	image->sourceData = nullptr;
	image->sourceLength = 0;
	image->deferredData = data;
	image->deferredLength = length;
	image->deferredOpaque = opaque;
}

#ifndef GEA_IMAGE_IDLE_DECODE_RELEASE_BYTES
#define GEA_IMAGE_IDLE_DECODE_RELEASE_BYTES (256 * 1024)
#endif

#if defined(ESP_PLATFORM) || defined(GEA_TEST_IMAGE_CACHE)
enum class CachePressure { None, Fragmented, Low };
static CachePressure imageCachePressure(std::size_t incoming)
{
#ifdef ESP_PLATFORM
	const auto free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
#else
	extern std::size_t testFreeImageRam();
	const auto free = testFreeImageRam();
#endif
	// ESP-IDF walks the entire heap under lock to find the largest block.
	// Reuse a healthy sample for up to 15 frames when free space is stable.
	// Check the total every frame and always probe before a new decode.
	static std::size_t sampledFree = 0;
	static unsigned remaining = 0;
	if (!incoming && remaining && free == sampledFree) {
		--remaining;
		return CachePressure::None;
	}
	remaining = 0;
	if (free < 768 * 1024 + incoming) return CachePressure::Low;
	if (free >= 1536 * 1024 + incoming) return CachePressure::None;
#ifdef ESP_PLATFORM
	const auto largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
#else
	extern std::size_t testLargestImageBlock();
	const auto largest = testLargestImageBlock();
#endif
	if (largest < 512 * 1024) return CachePressure::Fragmented;
	sampledFree = free;
	remaining = incoming ? 0 : 15;
	return CachePressure::None;
}
#endif

void ImageStore::releaseIdleDecodes()
{
	ImageStoreLock lock(slotMutex_);
	trimIdleLocked(0);
	for (int id = 0; id < kImageMax; ++id) {
#if defined(ESP_PLATFORM) || defined(GEA_TEST_IMAGE_CACHE)
		if (used_[id] && images_[id].sourceData) {
			if (touched_[id] || references_[id]) idleFrames[id] = 0;
			else if (idleFrames[id] < UINT16_MAX) ++idleFrames[id];
		}
#endif
		touched_[id] = false;
	}
}

void ImageStore::trimIdleLocked(std::size_t incoming)
{
#if defined(ESP_PLATFORM) || defined(GEA_TEST_IMAGE_CACHE)
	// Reserve decoder workspace and headroom for non-image allocations.
	// Recheck actual free bytes after each release (pages, alpha and variants).
	for (;;) {
		const auto pressure = imageCachePressure(incoming);
		if (pressure == CachePressure::None) break;
		int oldest = -1, small = -1;
		for (int i = 0; i < kImageMax; ++i) {
			if (!used_[i] || touched_[i] || references_[i] || retired_[i]) continue;
			const auto &im = images_[i];
			if (!im.sourceData || im.mutablePixels || (!im.storage && (!im.ownsPixels || !im.pixels))) continue;
			// Tiny icons rarely coalesce into a canvas-sized block. Reclaim
			// them only when larger candidates cannot cover the byte deficit.
			const auto bytes = std::size_t(im.width) * im.height * sizeof(pixel::native_t);
			auto &candidate = bytes >= 64 * 1024 ? oldest : small;
			if (candidate < 0 || idleFrames[i] > idleFrames[candidate]) candidate = i;
		}
		if (oldest < 0 && pressure == CachePressure::Low) oldest = small;
		if (oldest < 0) break;
		auto &image = images_[oldest];
#else
	(void)incoming;
	for (int id = 0; id < kImageMax; ++id) {
		ImageSlot &image = images_[id];
		if (touched_[id] || !used_[id] || references_[id] != 0 || retired_[id]) continue;
		if (!image.sourceData || (!image.storage && (!image.ownsPixels || !image.pixels)) || image.mutablePixels) continue;
		const std::size_t bytes = std::size_t(image.width) * image.height * sizeof(pixel::native_t);
		if (!image.storage && bytes < GEA_IMAGE_IDLE_DECODE_RELEASE_BYTES) continue;
#endif
#if GEA_IMAGE_STATS
		++stats.evicted;
#endif
		releaseStorage(image);
		ImageMemory::release(image.pixels);
		ImageMemory::release(image.alpha);
		releaseScaledVariants(image);
		image.pixels = nullptr;
		image.alpha = nullptr;
		image.ownsPixels = false;
		image.deferredData = image.sourceData;
		image.deferredLength = image.sourceLength;
		image.deferredOpaque = image.sourceOpaque;
		image.sourceData = nullptr;
		image.sourceLength = 0;
	}
}

int ImageStore::decode(const std::uint8_t *data, int length, int preferredSlot)
{
	return decodeWithHint(data, length, preferredSlot, false);
}

int ImageStore::decodeOpaque(const std::uint8_t *data, int length, int preferredSlot)
{
	return decodeWithHint(data, length, preferredSlot, true);
}

int ImageStore::width(int id) const { const ImageSlot *image = slot(id); return image ? image->width : 0; }
int ImageStore::height(int id) const { const ImageSlot *image = slot(id); return image ? image->height : 0; }
int ImageStore::frameCount(int id) const { const ImageSlot *image = slot(id); return image ? image->frameCount : 0; }
bool ImageStore::isAnimated(int id) const { const ImageSlot *image = slot(id); return image && image->frameCount > 1; }
ImageFormat ImageStore::format(int id) const { const ImageSlot *image = slot(id); return image ? image->format : ImageFormat::Unknown; }
bool ImageStore::playing(int id) const { const ImageSlot *image = slot(id); return image && image->playing; }
int ImageStore::currentFrame(int id) const { const ImageSlot *image = slot(id); return image ? image->currentFrame : 0; }
bool ImageStore::pixelsMayChange(const pixel::native_t *pixels) const
{
	if (!pixels) return false;
	for (int i = 0; i < kImageMax; i++) {
		// Anywhere inside the buffer: a dirty-rect putImageData draws rows that
		// start part-way into it (CanvasRenderingContext2D::drawPixelRows).
		const ImageSlot &image = images_[i];
		if (!used_[i] || !image.mutablePixels || !image.pixels) continue;
		const std::size_t count = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height);
		if (pixels >= image.pixels && pixels < image.pixels + count) return true;
	}
	return false;
}

ImageSource ImageStore::source(int id) const
{
	materializeDeferred(id, true);
	const auto *image = slot(id);
	if (!image) return {};
	touched_[id] = true;
	if (image->storage) return {nullptr, nullptr, image->storage->rows};
	return {image->pixels, image->alpha, nullptr};
}

// Only legacy raw-buffer readers need a linear copy. Keep the original
// pages alive for any recorded command that already references them.
void ImageStore::ensureContiguous(int id) const
{
	materializeDeferred(id);
	auto *image = const_cast<ImageStore *>(this)->slot(id);
	if (!image || !image->storage || image->pixels) return;
	ImageStoreLock lock(slotMutex_);
	if (!image->storage || image->pixels) return;
	const auto count = std::size_t(image->width) * image->height;
	const auto *rows = image->storage->rows;
	auto *pixels = ImageMemory::allocate<pixel::native_t>(count);
	if (!pixels) return;
	auto *alpha = rows[0].alpha ? ImageMemory::allocate<std::uint8_t>(count) : nullptr;
	if (rows[0].alpha && !alpha) { ImageMemory::release(pixels); return; }
	for (int y = 0; y < image->height; ++y) {
		const auto offset = std::size_t(y) * image->width;
		std::memcpy(pixels + offset, rows[y].pixels, image->width * sizeof(*pixels));
		if (alpha) std::memcpy(alpha + offset, rows[y].alpha, image->width);
	}
	image->alpha = alpha;
	image->ownsPixels = true;
	image->pixels = pixels;
}

const pixel::native_t *ImageStore::currentPixels(int id) const
{
	ensureContiguous(id);
	const ImageSlot *image = slot(id);
	if (!image) return nullptr;
	touched_[id] = true;
	return image->pixels;
}
const std::uint8_t *ImageStore::currentAlpha(int id) const
{
	ensureContiguous(id);
	const ImageSlot *image = slot(id);
	if (!image) return nullptr;
	touched_[id] = true;
	return image->alpha;
}

void ImageStore::setPlaying(int id, bool playing)
{
	ImageSlot *image = slot(id);
	if (image) image->playing = playing;
}

void ImageStore::seek(int id, int frame)
{
	ImageSlot *image = slot(id);
	if (!image || !image->gifDecoder || image->frameCount <= 1) return;
	if (frame < 0) frame = 0;
	if (frame >= image->frameCount) frame = image->frameCount - 1;

	auto *gif = static_cast<GIFIMAGE *>(image->gifDecoder);
	GIF_reset(gif);
	std::memset(image->pixels, 0, static_cast<std::size_t>(image->width) * image->height * sizeof(pixel::native_t));
	for (int f = 0; f <= frame; f++) decodeNextGifFrame(*image);
	image->currentFrame = frame;
	image->elapsedMs = 0;
}

bool ImageStore::advance(int id, int deltaMs)
{
	ImageSlot *image = slot(id);
	if (!image || !image->playing || image->frameCount <= 1 || !image->gifDecoder) return false;

	image->elapsedMs += deltaMs;
	bool changed = false;
	while (image->elapsedMs >= image->currentDelayMs && image->currentDelayMs > 0) {
		image->elapsedMs -= image->currentDelayMs;
		const int rc = decodeNextGifFrame(*image);
		if (rc < 0) break;
		image->currentFrame++;
		if (rc == 0) image->currentFrame = 0;
		changed = true;
	}
	return changed;
}

const pixel::native_t *ImageStore::framePixels(int id, int frame) const
{
	ensureContiguous(id);
	const ImageSlot *image = slot(id);
	if (!image || !image->pixels) return nullptr;
	if (image->frameCount > 1 && frame != image->currentFrame) return nullptr;
	return image->pixels;
}

bool ImageStore::rotate90(int id)
{
	ImageSlot *image = slot(id);
	if (!image || image->alpha || (!image->pixels && !image->storage)) return false;
	const int w = image->width;
	if (w != image->height || w <= 0) return false;
	if (image->storage && image->storage->rows[0].alpha) return false;
	// Rotate each ring in place. A legacy flat view, if requested, must
	// stay coherent with the owned pages without allocating another plane.
	auto rotate = [w](auto row) {
		for (int lo = 0; lo < w / 2; ++lo) {
			const int hi = w - 1 - lo;
			auto *top = row(lo);
			auto *bottom = row(hi);
			for (int x = lo; x < hi; ++x) {
				const int opposite = w - 1 - x;
				auto &right = row(x)[hi];
				auto &left = row(opposite)[lo];
				const auto saved = top[x];
				top[x] = right;
				right = bottom[opposite];
				bottom[opposite] = left;
				left = saved;
			}
		}
	};
	if (image->storage) rotate([&](int y) {
		return const_cast<pixel::native_t *>(image->storage->rows[y].pixels);
	});
	if (image->pixels) rotate([&](int y) { return image->pixels + std::size_t(y) * w; });
	releaseScaledVariants(*image);
	return true;
}

bool ImageStore::retain(int id)
{
	if (id < 0 || id >= kImageMax) return false;
	ImageStoreLock lock(slotMutex_);
	if (!slot(id)) return false;
	++references_[id];
	return true;
}

void ImageStore::release(int id)
{
	if (id < 0 || id >= kImageMax) return;
	ImageStoreLock lock(slotMutex_);
	if (!slot(id) || references_[id] == 0) return;
	if (--references_[id] == 0 && retired_[id]) disposeLocked(id);
}

int ImageStore::idForPixels(const pixel::native_t *pixels, int hint) const
{
	if (!pixels) return -1;
	ImageStoreLock lock(slotMutex_);
	// Canvas commands know the pinned source. Validate it under the same lock
	// as the fallback scan for callers supplying only a pixel pointer.
	if (hint >= 0 && hint < kImageMax && used_[hint] && images_[hint].pixels == pixels) return hint;
	for (int id = 0; id < kImageMax; ++id) {
		if (!used_[id]) continue;
		const ImageSlot &image = images_[id];
		if (image.pixels == pixels) return id;
		if (image.storage && image.storage->rows[0].pixels == pixels) return id;
		for (const ImageScaledVariant &variant : image.scaled)
			if (variant.pixels == pixels) return id;
	}
	return -1;
}

#ifndef GEA_IMAGE_SCALED_VARIANT_MAX_BYTES
#define GEA_IMAGE_SCALED_VARIANT_MAX_BYTES (1024 * 1024)
#endif

void ImageStore::releaseScaledVariants(ImageSlot &image)
{
	for (ImageScaledVariant &variant : image.scaled) {
		ImageMemory::release(variant.pixels);
		ImageMemory::release(variant.alpha);
		variant = ImageScaledVariant{};
	}
}

namespace {

// Canvas::drawImage's bilinear source mapping, verbatim: the cached variant must
// hold the pixels that filter would have written.
void scaledSourceAxis(int dest, int srcSize, int dstSize, int *i0, int *i1, int *frac)
{
	const int coord = (((dest * 2 + 1) * srcSize * 256) / (dstSize * 2)) - 128;
	if (coord <= 0 || srcSize == 1) {
		*i0 = 0;
		*i1 = 0;
		*frac = 0;
		return;
	}
	const int last = srcSize - 1;
	if (coord >= last * 256) {
		*i0 = last;
		*i1 = last;
		*frac = 0;
		return;
	}
	*i0 = coord / 256;
	*i1 = *i0 + 1;
	*frac = coord - *i0 * 256;
}

// The filter of Canvas::drawImage (scaled), writing into a w x h buffer instead
// of the framebuffer. `dstAlpha` is null for an opaque source, which the canvas
// also always writes opaque.
void resampleBilinear(ImageSource src, int srcW, int srcH,
                      pixel::native_t *dst, std::uint8_t *dstAlpha, int w, int h)
{
	for (int y = 0; y < h; y++) {
		int sy0 = 0, sy1 = 0, fy = 0;
		scaledSourceAxis(y, srcH, h, &sy0, &sy1, &fy);
		const auto row0 = src.row(sy0, srcW);
		const auto row1 = src.row(sy1, srcW);
		const int wy0 = 256 - fy;
		const int wy1 = fy;
		for (int x = 0; x < w; x++) {
			int sx0 = 0, sx1 = 0, fx = 0;
			scaledSourceAxis(x, srcW, w, &sx0, &sx1, &fx);
			const int wx0 = 256 - fx;
			const int wx1 = fx;
			const std::size_t out = static_cast<std::size_t>(y) * w + x;
#if GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
			if (!row0.alpha) {
				unsigned rSum = 0, gSum = 0, bSum = 0;
				auto addOpaque = [&](int sx, ImageRow row, unsigned weight) {
					if (!weight) return;
					int r = 0, g = 0, b = 0, unused = 0;
					pixel::unpackNative8(row.pixels[sx], &r, &g, &b, &unused);
					rSum += static_cast<unsigned>(r) * weight;
					gSum += static_cast<unsigned>(g) * weight;
					bSum += static_cast<unsigned>(b) * weight;
				};
				addOpaque(sx0, row0, wx0 * wy0);
				addOpaque(sx1, row0, wx1 * wy0);
				addOpaque(sx0, row1, wx0 * wy1);
				addOpaque(sx1, row1, wx1 * wy1);
				dst[out] = pixel::packNative8((rSum + 32768) >> 16, (gSum + 32768) >> 16, (bSum + 32768) >> 16, 255);
				continue;
			}
#endif
			float rSum = 0.0f, gSum = 0.0f, bSum = 0.0f, alphaSum = 0.0f;
			auto addSample = [&](int sx, ImageRow row, int weight) {
				if (weight <= 0) return;
				const int a = row.opacity(sx);
				if (a <= 0) return;
				int r = 0, g = 0, b = 0, sa = 0;
				pixel::unpackNative8(row.pixels[sx], &r, &g, &b, &sa);
				const float aw = static_cast<float>(a * weight);
				rSum += static_cast<float>(r) * aw;
				gSum += static_cast<float>(g) * aw;
				bSum += static_cast<float>(b) * aw;
				alphaSum += aw;
			};
			addSample(sx0, row0, wx0 * wy0);
			addSample(sx1, row0, wx1 * wy0);
			addSample(sx0, row1, wx0 * wy1);
			addSample(sx1, row1, wx1 * wy1);
			if (alphaSum <= 0.0f) {
				dst[out] = 0;
				if (dstAlpha) dstAlpha[out] = 0;
				continue;
			}
			const float invAlpha = 1.0f / alphaSum;
			const int outA = static_cast<int>(alphaSum * (1.0f / 65536.0f) + 0.5f);
			dst[out] = pixel::packNative8(static_cast<int>(rSum * invAlpha + 0.5f), static_cast<int>(gSum * invAlpha + 0.5f),
			                              static_cast<int>(bSum * invAlpha + 0.5f), 255);
			if (dstAlpha) dstAlpha[out] = static_cast<std::uint8_t>(outA >= 255 ? 255 : outA);
		}
	}
}

}  // namespace

bool ImageStore::scaledPixels(int id, int w, int h, const pixel::native_t **pixels, const std::uint8_t **alpha)
{
	if (!pixels || !alpha || w <= 0 || h <= 0) return false;
	const auto input = source(id);
	ImageStoreLock lock(slotMutex_);
	ImageSlot *image = slot(id);
	if (!image || !input) return false;
	if (input.rows ? (!image->storage || image->storage->rows != input.rows) : image->pixels != input.pixels) return false;
	if (image->frameCount > 1 || image->mutablePixels) return false;
	const int srcW = image->width;
	const int srcH = image->height;
	// Minifying draws take the canvas's nearest path, already a plain indexed copy.
	if (srcW <= 0 || srcH <= 0 || (w <= srcW && h <= srcH)) return false;
	const std::size_t count = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
	if (count * sizeof(pixel::native_t) > GEA_IMAGE_SCALED_VARIANT_MAX_BYTES) return false;
	for (const ImageScaledVariant &variant : image->scaled) {
		if (variant.pixels && variant.width == w && variant.height == h) {
			*pixels = variant.pixels;
			*alpha = variant.alpha;
			return true;
		}
	}
	ImageScaledVariant *vacant = nullptr;
	for (ImageScaledVariant &variant : image->scaled)
		if (!variant.pixels) {
			vacant = &variant;
			break;
		}
	if (!vacant) return false;
	pixel::native_t *dst = ImageMemory::allocate<pixel::native_t>(count);
	if (!dst) return false;
	std::uint8_t *dstAlpha = nullptr;
	if (input.hasAlpha()) {
		dstAlpha = ImageMemory::allocate<std::uint8_t>(count);
		if (!dstAlpha) {
			ImageMemory::release(dst);
			return false;
		}
	}
	resampleBilinear(input, srcW, srcH, dst, dstAlpha, w, h);
	vacant->width = w;
	vacant->height = h;
	vacant->pixels = dst;
	vacant->alpha = dstAlpha;
	*pixels = dst;
	*alpha = dstAlpha;
	return true;
}

void ImageStore::dispose(int id)
{
	ImageStoreLock lock(slotMutex_);
	if (!slot(id)) return;
	retired_[id] = true;
	if (references_[id] == 0) disposeLocked(id);
}

void ImageStore::disposeLocked(int id)
{
	if (id < 0 || id >= kImageMax) return;
	touched_[id] = false;
	ImageSlot *image = &images_[id];

	releaseStorage(*image);
	if (image->gifDecoder) {
		GIF_close(static_cast<GIFIMAGE *>(image->gifDecoder));
		ImageMemory::release(image->gifDecoder);
	}
	ImageMemory::release(image->gifData);
	if (image->ownsPixels) ImageMemory::release(image->pixels);
	ImageMemory::release(image->alpha);
	releaseScaledVariants(*image);
	*image = ImageSlot{};
	used_[id] = false;
	references_[id] = 0;
	retired_[id] = false;
}

void ImageStore::disposeAll()
{
	ImageStoreLock lock(slotMutex_);
	for (int i = 0; i < kImageMax; i++) {
		if (used_[i]) {
			retired_[i] = true;
			if (references_[i] == 0) disposeLocked(i);
		}
	}
}

void ImageStore::disposeEverything()
{
	ImageStoreLock lock(slotMutex_);
	for (int i = 0; i < kImageMax; i++)
		if (used_[i]) disposeLocked(i);
}

int ImageStore::registerBuffer(pixel::native_t *pixels, int width, int height, int preferredSlot, bool takeOwnership)
{
	if (!pixels || width <= 0 || height <= 0) return -1;

	ImageStoreLock lock(slotMutex_);
	const int id = findFreeSlot(preferredSlot);
	if (id < 0) return -1;
	if (used_[id]) disposeLocked(id);

	ImageSlot &image = images_[id];
	image = ImageSlot{};
	image.width = width;
	image.height = height;
	image.frameCount = 1;
	image.pixels = pixels;
	image.ownsPixels = takeOwnership;
	image.mutablePixels = true;
	image.loopCount = 0;
	image.playing = false;
	used_[id] = true;
	return id;
}

}  // namespace gea::framework::graphics
