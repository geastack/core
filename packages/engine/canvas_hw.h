#pragma once

// The 2D hardware a canvas hands its large raster jobs to: the PPA (pixel-
// processing accelerator) on the ESP32-P4 and ESP32-S31. CSS needs nothing new
// for it -- a page background, a translucent veil, an <img> laid out or
// transform-scaled to a size other than its own, an image fading in -- all
// arrive here through the ordinary Canvas calls, which take the hardware path
// when a job is big enough to repay its setup and fall back to the CPU for
// anything it cannot express. Elsewhere this header compiles to nothing.
//
// The jobs and the passes they take:
//   fill        one PPA fill, straight into the picture.
//   fillBlend   a colour blended over the picture at a fixed alpha.
//   copy        an opaque image copied 1:1 (a pure byte copy, any endianness).
//   blendImage  an opaque image blended 1:1 at a fixed alpha.
//   scale       an opaque image resampled to an exact size.
// The SRM engine scales in steps of 1/16 per macro block, so one pass reaches
// only some sizes; two passes (the first into scratch) reach nearly every size.
// A panel that wants its RGB565 pixels big-endian (GEA_EMBEDDED_PIXEL_PANEL_ENDIAN)
// keeps the framebuffer byte-swapped, and the PPA can swap bytes only on its way
// in: such a board's blends and scales work in little-endian scratch and finish
// with a 1:1 SRM pass that swaps on input, writing big-endian pixels.
//
// Coherency: the PPA reads and writes memory, not the cache. The driver writes
// back its inputs and drops the output window from the cache, but drops the
// output's whole rows (and the partial cache lines at their ends) without
// writing them back -- so pixels the CPU drew beside the block in those rows
// would be lost. Every pass into the picture writes its rows' lines back first.
// The window's first and last lines also reach into the rows just outside the
// block, which a parallel band on the other core may be drawing; so the
// hardware writes only the block's inner rows and the CPU draws its first and
// last row (the callers in canvas.cpp do that).

#include "pixel.h"

#include <cstddef>
#include <cstdint>

#if defined(ESP_PLATFORM)
#include "soc/soc_caps.h"
#endif

#if defined(ESP_PLATFORM) && defined(SOC_PPA_SUPPORTED) && SOC_PPA_SUPPORTED && __has_include("driver/ppa.h") && \
    GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565 && !GEA_PIXEL_STORAGE_PACKED && !GEA_EMBEDDED_DISPLAY_ROTATE_LANDSCAPE
#define GEA_CANVAS_HW 1
#else
#define GEA_CANVAS_HW 0
#endif

#ifndef GEA_CANVAS_HW_ENABLED
#define GEA_CANVAS_HW_ENABLED 1
#endif

#if GEA_CANVAS_HW

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "hal/ppa_ll.h"

namespace gea::framework::graphics::canvas_hw {

// Measured on the ESP32-S31 (byte-swapped QSPI framebuffer in PSRAM), CPU vs
// PPA in microseconds: fill 200x100 234/274, 480x100 780/549, 480x478
// 3781/2246; colour blend 200x100 1446/1368, 480x100 3684/2785, 480x478
// 17714/11677; scale 144->100 425/1188, 192->300 4582/3842, 192->470
// 11389/13039. A job pays ~220us of setup, cache maintenance and a context
// switch before its first pixel, and the caller waits for it: below ~40k pixels
// the CPU is as fast or faster. A very large magnification is the CPU's too,
// its passes outgrowing the saving. What decides that is the ratio, not the
// size: up to 2x on each axis the hardware wins at any size (a 320x200 frame
// shown at 480x362 is one pass), past it the CPU does. Scaling down a small
// image is the CPU's (it samples; the PPA filters every source pixel), but a
// large one -- a 640x480 frame shown at 480x360, one exact pass at 12/16 --
// took 42.5 ms a frame on the CPU, sampled and tinted, and 34 ms on the PPA.
constexpr int kMinPixels = 40000;
constexpr int kMaxMagnification = 2;
constexpr bool kSwap = GEA_EMBEDDED_PIXEL_PANEL_ENDIAN != 0;
constexpr int kCores = 2;

// The physical picture a canvas draws into: rows top to bottom as stored.
struct Picture {
	pixel::native_t *base = nullptr;
	int stride = 0;  // pixels
	int rows = 0;
};

struct Stats {
	std::atomic<std::uint32_t> fills{0}, fillBlends{0}, copies{0}, blends{0}, scales{0}, rejected{0}, failed{0};
	std::atomic<std::uint64_t> pixels{0}, us{0};
};
inline Stats &stats()
{
	static Stats s;
	return s;
}

namespace detail {

struct CoreState {
	ppa_client_handle_t srm = nullptr, blend = nullptr, fill = nullptr;
	bool srmFailed = false, blendFailed = false, fillFailed = false;
	// Two scratch pictures (scale's first and second pass), and the A8 plane a
	// colour blend reads as its foreground (its values are replaced by the fixed
	// alpha, but the engine still streams it).
	pixel::native_t *scratch[3] = {nullptr, nullptr, nullptr};
	std::size_t scratchBytes[3] = {0, 0, 0};
	std::uint8_t *plane = nullptr;
	std::size_t planeBytes = 0;
};

inline CoreState &core()
{
	static CoreState states[kCores];
	const int id = esp_cpu_get_core_id();
	return states[id >= 0 && id < kCores ? id : 0];
}

// The largest cache line in the chip's hierarchy (the P4's L2 can be set to
// 128 bytes): aligning to it satisfies every level's alignment.
inline std::size_t lineSize() { return 128; }

inline ppa_client_handle_t client(ppa_operation_t op)
{
	auto &s = core();
	ppa_client_handle_t &h = op == PPA_OPERATION_SRM ? s.srm : op == PPA_OPERATION_BLEND ? s.blend : s.fill;
	bool &failed = op == PPA_OPERATION_SRM ? s.srmFailed : op == PPA_OPERATION_BLEND ? s.blendFailed : s.fillFailed;
	if (h || failed) return h;
	ppa_client_config_t config{};
	config.oper_type = op;
	config.max_pending_trans_num = 1;
	config.data_burst_length = PPA_DATA_BURST_LENGTH_128;
	if (ppa_register_client(&config, &h) != ESP_OK) {
		h = nullptr;
		failed = true;
	}
	return h;
}

inline std::size_t roundUp(std::size_t v, std::size_t a) { return (v + a - 1) & ~(a - 1); }

// Scratch picture `which`, at least `pixels` big, cache-line aligned and padded.
inline pixel::native_t *scratch(int which, std::size_t pixels, std::size_t *bytesOut)
{
	auto &s = core();
	const std::size_t need = roundUp(pixels * sizeof(pixel::native_t), lineSize());
	if (need > s.scratchBytes[which]) {
		heap_caps_free(s.scratch[which]);
		s.scratch[which] = static_cast<pixel::native_t *>(
			heap_caps_aligned_alloc(lineSize(), need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
		s.scratchBytes[which] = s.scratch[which] ? need : 0;
	}
	*bytesOut = s.scratchBytes[which];
	return s.scratch[which];
}

inline std::uint8_t *plane(std::size_t bytes)
{
	auto &s = core();
	if (bytes > s.planeBytes) {
		heap_caps_free(s.plane);
		const std::size_t need = roundUp(bytes, lineSize());
		s.plane = static_cast<std::uint8_t *>(heap_caps_aligned_calloc(lineSize(), 1, need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
		s.planeBytes = s.plane ? need : 0;
	}
	return s.plane;
}

}  // namespace detail

// Room for `pixels` saved pixels (a rounded image's corners), per core.
inline pixel::native_t *cornerBuffer(std::size_t pixels)
{
	struct Buffer {
		pixel::native_t *data = nullptr;
		std::size_t size = 0;
	};
	static Buffer buffers[kCores];
	const int id = esp_cpu_get_core_id();
	Buffer &b = buffers[id >= 0 && id < kCores ? id : 0];
	if (pixels > b.size) {
		heap_caps_free(b.data);
		b.data = static_cast<pixel::native_t *>(heap_caps_malloc(pixels * sizeof(pixel::native_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
		b.size = b.data ? pixels : 0;
	}
	return b.data;
}

namespace detail {

inline std::size_t pictureBytes(const Picture &p) { return static_cast<std::size_t>(p.stride) * p.rows * sizeof(pixel::native_t); }

// Write back the cache lines covering rows [row0, row0 + rows) of the picture,
// widened to whole lines, before a PPA pass that writes those rows: the driver
// only invalidates them, which would drop the CPU's pixels beside the block.
inline void writeBackRows(const Picture &p, int row0, int rows)
{
	const std::uintptr_t line = lineSize();
	const auto start = reinterpret_cast<std::uintptr_t>(p.base + static_cast<std::size_t>(row0) * p.stride);
	const std::uintptr_t end = start + static_cast<std::size_t>(rows) * p.stride * sizeof(pixel::native_t);
	const std::uintptr_t a = start & ~(line - 1);
	const std::uintptr_t b = (end + line - 1) & ~(line - 1);
	esp_cache_msync(reinterpret_cast<void *>(a), b - a, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
}

// Output size of one SRM pass over `in` pixels at k/16, as the engine produces
// it: macro block by macro block, each scaled and truncated on its own.
inline int srmOut(int in, int k)
{
	static const int mb = ppa_ll_srm_get_mb_size(PPA_LL_GET_HW) == PPA_LL_SRM_MB_SIZE_16_16 ? 16 : 32;
	const int frag = PPA_LL_SRM_SCALING_FRAG_MAX;
	const int full = in / mb;
	const int left = in % mb;
	return full * (mb * k / frag) + left * k / frag;
}

inline bool kValid(int k) { return k >= 1 && k < PPA_LL_SRM_SCALING_INT_MAX * PPA_LL_SRM_SCALING_FRAG_MAX; }

// One SRM pass. `in`/`out` are whole pictures; blocks are given by offsets. The
// caller writes back an output that the CPU also draws into.
inline bool srm(const pixel::native_t *in, int inW, int inH, int bx, int by, int bw, int bh, bool swap,
                pixel::native_t *out, std::size_t outBytes, int outW, int outH, int ox, int oy, int kx, int ky, bool mirrorY)
{
	ppa_client_handle_t h = client(PPA_OPERATION_SRM);
	if (!h) return false;
	ppa_srm_oper_config_t c{};
	c.in.buffer = in;
	c.in.pic_w = static_cast<std::uint32_t>(inW);
	c.in.pic_h = static_cast<std::uint32_t>(inH);
	c.in.block_w = static_cast<std::uint32_t>(bw);
	c.in.block_h = static_cast<std::uint32_t>(bh);
	c.in.block_offset_x = static_cast<std::uint32_t>(bx);
	c.in.block_offset_y = static_cast<std::uint32_t>(by);
	c.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
	c.out.buffer = out;
	c.out.buffer_size = static_cast<std::uint32_t>(outBytes);
	c.out.pic_w = static_cast<std::uint32_t>(outW);
	c.out.pic_h = static_cast<std::uint32_t>(outH);
	c.out.block_offset_x = static_cast<std::uint32_t>(ox);
	c.out.block_offset_y = static_cast<std::uint32_t>(oy);
	c.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
	c.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
	// k / 16 is exact in a float, so the driver recovers k.
	c.scale_x = static_cast<float>(kx) / PPA_LL_SRM_SCALING_FRAG_MAX;
	c.scale_y = static_cast<float>(ky) / PPA_LL_SRM_SCALING_FRAG_MAX;
	c.mirror_y = mirrorY;
	c.byte_swap = swap;
	c.mode = PPA_TRANS_MODE_BLOCKING;
	return ppa_do_scale_rotate_mirror(h, &c) == ESP_OK;
}

// A blend pass: foreground (an RGB565 picture, or an A8 plane carrying `color`)
// over the background at a fixed alpha, into `out`.
inline bool blend(const void *bg, int bgW, int bgH, int bgx, int bgy, bool bgSwap, const void *fg, bool fgIsPlane, int fgW,
                  int fgH, int fgx, int fgy, bool fgSwap, std::uint32_t rgb888, std::uint8_t alpha, void *out, std::size_t outBytes,
                  int outW, int outH, int ox, int oy, int w, int h)
{
	ppa_client_handle_t hd = client(PPA_OPERATION_BLEND);
	if (!hd) return false;
	ppa_blend_oper_config_t c{};
	c.in_bg.buffer = bg;
	c.in_bg.pic_w = static_cast<std::uint32_t>(bgW);
	c.in_bg.pic_h = static_cast<std::uint32_t>(bgH);
	c.in_bg.block_w = static_cast<std::uint32_t>(w);
	c.in_bg.block_h = static_cast<std::uint32_t>(h);
	c.in_bg.block_offset_x = static_cast<std::uint32_t>(bgx);
	c.in_bg.block_offset_y = static_cast<std::uint32_t>(bgy);
	c.in_bg.blend_cm = PPA_BLEND_COLOR_MODE_RGB565;
	c.in_fg.buffer = fg;
	c.in_fg.pic_w = static_cast<std::uint32_t>(fgW);
	c.in_fg.pic_h = static_cast<std::uint32_t>(fgH);
	c.in_fg.block_w = static_cast<std::uint32_t>(w);
	c.in_fg.block_h = static_cast<std::uint32_t>(h);
	c.in_fg.block_offset_x = static_cast<std::uint32_t>(fgx);
	c.in_fg.block_offset_y = static_cast<std::uint32_t>(fgy);
	c.in_fg.blend_cm = fgIsPlane ? PPA_BLEND_COLOR_MODE_A8 : PPA_BLEND_COLOR_MODE_RGB565;
	c.out.buffer = out;
	c.out.buffer_size = static_cast<std::uint32_t>(outBytes);
	c.out.pic_w = static_cast<std::uint32_t>(outW);
	c.out.pic_h = static_cast<std::uint32_t>(outH);
	c.out.block_offset_x = static_cast<std::uint32_t>(ox);
	c.out.block_offset_y = static_cast<std::uint32_t>(oy);
	c.out.blend_cm = PPA_BLEND_COLOR_MODE_RGB565;
	c.bg_byte_swap = bgSwap;
	c.fg_byte_swap = fgSwap && !fgIsPlane;
	c.bg_alpha_update_mode = PPA_ALPHA_FIX_VALUE;
	c.bg_alpha_fix_val = 255;
	c.fg_alpha_update_mode = PPA_ALPHA_FIX_VALUE;
	c.fg_alpha_fix_val = alpha;
	if (fgIsPlane) {
		c.fg_fix_rgb_val.r = static_cast<std::uint8_t>(rgb888 >> 16);
		c.fg_fix_rgb_val.g = static_cast<std::uint8_t>(rgb888 >> 8);
		c.fg_fix_rgb_val.b = static_cast<std::uint8_t>(rgb888);
	}
	c.mode = PPA_TRANS_MODE_BLOCKING;
	return ppa_do_blend(hd, &c) == ESP_OK;
}

// The true R5G6B5 fields of a native pixel: what a blend sees once it has
// swapped a byte-swapped picture on its way in.
inline std::uint16_t trueFields(pixel::native_t v)
{
	const std::uint16_t raw = static_cast<std::uint16_t>(v);
	return kSwap ? static_cast<std::uint16_t>((raw >> 8) | (raw << 8)) : raw;
}

// 8-bit channels whose 565 truncation and rounding both give back `fields`.
inline std::uint32_t rgb888Of(std::uint16_t fields)
{
	const std::uint32_t r5 = (fields >> 11) & 31, g6 = (fields >> 5) & 63, b5 = fields & 31;
	const std::uint32_t r = (r5 << 3) | (r5 >> 2), g = (g6 << 2) | (g6 >> 4), b = (b5 << 3) | (b5 >> 2);
	return (r << 16) | (g << 8) | b;
}

// Swap-copy `rows` LE scratch rows into the picture's byte order (a 1:1 SRM pass
// with input byte swap). On a board without the swap, the caller writes straight
// to the picture instead.
inline bool finish(const pixel::native_t *src, int srcW, int srcH, int sx, int sy, const Picture &p, int x, int row0, int w, int rows,
                   bool swap)
{
	writeBackRows(p, row0, rows);
	return srm(src, srcW, srcH, sx, sy, w, rows, swap, p.base, pictureBytes(p), p.stride, p.rows, x, row0, 16, 16, false);
}

inline bool timed(bool ok, std::int64_t t0, std::size_t px)
{
	auto &s = stats();
	const std::int64_t now = esp_timer_get_time();
	if (ok) {
		s.pixels += px;
		s.us += static_cast<std::uint64_t>(now - t0);
	} else {
		s.failed++;
	}
#if GEA_EMBEDDED_PERF
	// Perf builds report the hardware's share every two seconds.
	static std::atomic<std::int64_t> lastReport{0};
	std::int64_t last = lastReport.load(std::memory_order_relaxed);
	if (now - last > 2000000 && lastReport.compare_exchange_strong(last, now)) {
		std::printf("[canvas-hw] fill=%u fillBlend=%u copy=%u blend=%u scale=%u rejected=%u failed=%u px=%llu us=%llu\n",
		            static_cast<unsigned>(s.fills.exchange(0)), static_cast<unsigned>(s.fillBlends.exchange(0)),
		            static_cast<unsigned>(s.copies.exchange(0)), static_cast<unsigned>(s.blends.exchange(0)),
		            static_cast<unsigned>(s.scales.exchange(0)), static_cast<unsigned>(s.rejected.exchange(0)),
		            static_cast<unsigned>(s.failed.exchange(0)), static_cast<unsigned long long>(s.pixels.exchange(0)),
		            static_cast<unsigned long long>(s.us.exchange(0)));
	}
#endif
	return ok;
}

}  // namespace detail

// Whether jobs on this picture can go to the hardware at all.
inline bool usable(const Picture &p)
{
	if (!GEA_CANVAS_HW_ENABLED || !p.base || p.stride <= 0 || p.rows <= 0) return false;
	if (!esp_ptr_external_ram(p.base) && !esp_ptr_internal(p.base)) return false;
	const std::size_t line = detail::lineSize();
	return (reinterpret_cast<std::uintptr_t>(p.base) & (line - 1)) == 0 && (detail::pictureBytes(p) & (line - 1)) == 0;
}

// Whether a block is worth a hardware job: big enough, and with inner rows
// (the first and last row are always the CPU's, see the header comment).
inline bool worth(int w, int h) { return w > 0 && h >= 3 && w * h >= kMinPixels; }

namespace detail {

inline pixel::native_t *row(const Picture &p, int r) { return p.base + static_cast<std::size_t>(r) * p.stride; }

// One row of an LE scratch image written into the picture's byte order.
inline void rowFromScratch(pixel::native_t *dst, const pixel::native_t *src, int n)
{
	if (kSwap)
		for (int i = 0; i < n; i++) dst[i] = pixel::byteSwap16(src[i]);
	else
		std::memcpy(dst, src, static_cast<std::size_t>(n) * sizeof(pixel::native_t));
}

}  // namespace detail

// Opaque fill of the block at physical rows [row0, row0 + h).
inline bool fill(const Picture &p, int x, int row0, int w, int h, pixel::native_t color)
{
	ppa_client_handle_t hd = detail::client(PPA_OPERATION_FILL);
	if (!hd) return false;
	const std::int64_t t0 = esp_timer_get_time();
	ppa_fill_oper_config_t c{};
	// A fill writes the colour's fields as a little-endian word, with no swap
	// anywhere: give it the stored value itself, whatever the panel's byte order.
	c.out.buffer = p.base;
	c.out.buffer_size = static_cast<std::uint32_t>(detail::pictureBytes(p));
	c.out.pic_w = static_cast<std::uint32_t>(p.stride);
	c.out.pic_h = static_cast<std::uint32_t>(p.rows);
	c.out.block_offset_x = static_cast<std::uint32_t>(x);
	c.out.block_offset_y = static_cast<std::uint32_t>(row0 + 1);
	c.out.fill_cm = PPA_FILL_COLOR_MODE_RGB565;
	c.fill_block_w = static_cast<std::uint32_t>(w);
	c.fill_block_h = static_cast<std::uint32_t>(h - 2);
	const std::uint32_t rgb = detail::rgb888Of(static_cast<std::uint16_t>(color));
	c.fill_argb_color.a = 255;
	c.fill_argb_color.r = static_cast<std::uint8_t>(rgb >> 16);
	c.fill_argb_color.g = static_cast<std::uint8_t>(rgb >> 8);
	c.fill_argb_color.b = static_cast<std::uint8_t>(rgb);
	c.mode = PPA_TRANS_MODE_BLOCKING;
	// The fill writes its rows back and invalidates them itself.
	const bool ok = ppa_do_fill(hd, &c) == ESP_OK;
	if (ok) {
		pixel::fillNative(detail::row(p, row0) + x, w, color);
		pixel::fillNative(detail::row(p, row0 + h - 1) + x, w, color);
		stats().fills++;
	}
	return detail::timed(ok, t0, static_cast<std::size_t>(w) * h);
}

// `color` at `alpha` over the block.
inline bool fillBlend(const Picture &p, int x, int row0, int w, int h, pixel::native_t color, std::uint8_t alpha)
{
	const std::int64_t t0 = esp_timer_get_time();
	std::uint8_t *a8 = detail::plane(static_cast<std::size_t>(w) * h);
	if (!a8) return false;
	const std::uint32_t rgb = detail::rgb888Of(detail::trueFields(color));
	const int inner = h - 2;
	bool ok;
	if (!kSwap) {
		detail::writeBackRows(p, row0 + 1, inner);
		ok = detail::blend(p.base, p.stride, p.rows, x, row0 + 1, false, a8, true, w, inner, 0, 0, false, rgb, alpha, p.base,
		                   detail::pictureBytes(p), p.stride, p.rows, x, row0 + 1, w, inner);
	} else {
		std::size_t bytes = 0;
		pixel::native_t *tmp = detail::scratch(0, static_cast<std::size_t>(w) * inner, &bytes);
		ok = tmp &&
		     detail::blend(p.base, p.stride, p.rows, x, row0 + 1, true, a8, true, w, inner, 0, 0, false, rgb, alpha, tmp, bytes, w, inner,
		                   0, 0, w, inner) &&
		     detail::finish(tmp, w, inner, 0, 0, p, x, row0 + 1, w, inner, true);
	}
	if (ok) {
		for (const int r : {row0, row0 + h - 1}) {
			pixel::native_t *d = detail::row(p, r) + x;
			for (int i = 0; i < w; i++) d[i] = pixel::blendNative(color, d[i], alpha);
		}
		stats().fillBlends++;
	}
	return detail::timed(ok, t0, static_cast<std::size_t>(w) * h);
}

// The block of an opaque source picture at (sx, sy) copied 1:1. A pure byte
// copy: the byte order passes through unchanged.
inline bool copy(const Picture &p, int x, int row0, int w, int h, const pixel::native_t *src, int srcStride, int srcRows, int sx, int sy)
{
	const std::int64_t t0 = esp_timer_get_time();
	const bool ok = detail::finish(src, srcStride, srcRows, sx, sy + 1, p, x, row0 + 1, w, h - 2, false);
	if (ok) {
		for (const int r : {0, h - 1})
			std::memcpy(detail::row(p, row0 + r) + x, src + static_cast<std::size_t>(sy + r) * srcStride + sx,
			            static_cast<std::size_t>(w) * sizeof(pixel::native_t));
		stats().copies++;
	}
	return detail::timed(ok, t0, static_cast<std::size_t>(w) * h);
}

// The block of an opaque source picture blended 1:1 at `alpha`.
inline bool blendImage(const Picture &p, int x, int row0, int w, int h, const pixel::native_t *src, int srcStride, int srcRows, int sx,
                       int sy, std::uint8_t alpha)
{
	const std::int64_t t0 = esp_timer_get_time();
	const int inner = h - 2;
	bool ok;
	if (!kSwap) {
		detail::writeBackRows(p, row0 + 1, inner);
		ok = detail::blend(p.base, p.stride, p.rows, x, row0 + 1, false, src, false, srcStride, srcRows, sx, sy + 1, false, 0, alpha, p.base,
		                   detail::pictureBytes(p), p.stride, p.rows, x, row0 + 1, w, inner);
	} else {
		std::size_t bytes = 0;
		pixel::native_t *tmp = detail::scratch(0, static_cast<std::size_t>(w) * inner, &bytes);
		ok = tmp &&
		     detail::blend(p.base, p.stride, p.rows, x, row0 + 1, true, src, false, srcStride, srcRows, sx, sy + 1, true, 0, alpha, tmp,
		                   bytes, w, inner, 0, 0, w, inner) &&
		     detail::finish(tmp, w, inner, 0, 0, p, x, row0 + 1, w, inner, true);
	}
	if (ok) {
		for (const int r : {0, h - 1}) {
			pixel::native_t *d = detail::row(p, row0 + r) + x;
			const pixel::native_t *s = src + static_cast<std::size_t>(sy + r) * srcStride + sx;
			for (int i = 0; i < w; i++) d[i] = pixel::blendNative(s[i], d[i], alpha);
		}
		stats().blends++;
	}
	return detail::timed(ok, t0, static_cast<std::size_t>(w) * h);
}

// A plan for resampling `src` pixels to `dst`: one pass at k1, or two (k1 then
// k2). The SRM steps in 1/16 per macro block, so an exact size is often out of
// reach; the plan then lands on the nearest size a few pixels larger and the
// caller shows its centre -- a zoom of at most ~3%, invisible on an image that
// is being resized, while sizes the engine can reach exactly stay exact.
struct AxisPlan {
	int k1 = 0, out1 = 0, k2 = 16, out = 0;
	bool ok() const { return k1 > 0; }
	bool twoPass() const { return k2 != 16; }
	int crop(int dst) const { return (out - dst) / 2; }
};

inline AxisPlan planAxis(int src, int dst)
{
	AxisPlan best;
	if (src <= 0 || dst <= 0) return best;
	const int frag = PPA_LL_SRM_SCALING_FRAG_MAX;
	const int tolerance = std::max(2, dst / 32);
	const int center = (dst * frag + src / 2) / src;
	int bestCost = 1 << 30;
	auto consider = [&](int k1, int out1, int k2, int out, int cost) {
		if (out < dst || out > dst + tolerance || cost >= bestCost) return;
		bestCost = cost;
		best = AxisPlan{k1, out1, k2, out};
	};
	for (int k1 = std::max(1, center - 4); k1 <= center + 4; k1++) {
		if (!detail::kValid(k1)) continue;
		const int out1 = detail::srmOut(src, k1);
		if (out1 <= 0) continue;
		// Overshoot costs most, then a second pass, then distance from 1:1 in it.
		consider(k1, out1, 16, out1, (out1 - dst) * 64);
		for (int k2 = 10; k2 <= 23; k2++) {
			if (k2 == 16) continue;
			const int out = detail::srmOut(out1, k2);
			consider(k1, out1, k2, out, (out - dst) * 64 + 16 + (k2 > 16 ? k2 - 16 : 16 - k2));
		}
	}
	return best;
}

// The opaque `src` resampled for a dstW x dstH box into little-endian scratch
// (native order on a board without the swap): an image of planned size whose
// centre dstW x dstH is the box. Null when out of reach. Stays valid until the
// next job on this core.
struct Resampled {
	const pixel::native_t *pixels = nullptr;
	int width = 0, height = 0, cropX = 0, cropY = 0;
};

inline Resampled scaled(const pixel::native_t *src, int srcW, int srcH, int dstW, int dstH, pixel::native_t tintColor = 0,
                        std::uint8_t tint = 0)
{
	const AxisPlan ax = planAxis(srcW, dstW);
	const AxisPlan ay = planAxis(srcH, dstH);
	if (!ax.ok() || !ay.ok()) {
		stats().rejected++;
		return {};
	}
	bool swapIn = kSwap;
	if (tint) {
		// The tint colour blended over the whole source first, into
		// little-endian scratch: a blend pass over the source's pixels, which
		// are fewer than the scaled image's.
		std::size_t bytes0 = 0;
		const std::size_t count = static_cast<std::size_t>(srcW) * srcH;
		pixel::native_t *t = detail::scratch(2, count, &bytes0);
		std::uint8_t *a8 = detail::plane(count);
		if (!t || !a8 ||
		    !detail::blend(src, srcW, srcH, 0, 0, kSwap, a8, true, srcW, srcH, 0, 0, false,
		                   detail::rgb888Of(detail::trueFields(tintColor)), tint, t, bytes0, srcW, srcH, 0, 0, srcW, srcH))
			return {};
		src = t;
		swapIn = false;
	}
	std::size_t bytes1 = 0;
	pixel::native_t *s1 = detail::scratch(0, static_cast<std::size_t>(ax.out1) * ay.out1, &bytes1);
	if (!s1 || !detail::srm(src, srcW, srcH, 0, 0, srcW, srcH, swapIn, s1, bytes1, ax.out1, ay.out1, 0, 0, ax.k1, ay.k1, false))
		return {};
	if (ax.twoPass() || ay.twoPass()) {
		std::size_t bytes2 = 0;
		pixel::native_t *s2 = detail::scratch(1, static_cast<std::size_t>(ax.out) * ay.out, &bytes2);
		if (!s2 || !detail::srm(s1, ax.out1, ay.out1, 0, 0, ax.out1, ay.out1, false, s2, bytes2, ax.out, ay.out, 0, 0, ax.k2, ay.k2, false))
			return {};
		s1 = s2;
	}
	return Resampled{s1, ax.out, ay.out, ax.crop(dstW), ay.crop(dstH)};
}

// The visible part [vx, vx + w) x [vy, vy + h) of the resampled image placed at
// (x, row0) of the picture.
inline bool scale(const Picture &p, int x, int row0, const pixel::native_t *src, int srcW, int srcH, int dstW, int dstH, int vx, int vy,
                  int w, int h, pixel::native_t tintColor = 0, std::uint8_t tint = 0)
{
	// Up to kMaxMagnification either way on each axis. (A large picture shown
	// smaller -- a 640x480 frame at 480x360 -- is one exact pass at 12/16, which
	// beats the CPU's sampling once it is tinted or this big.)
	if ((dstW == srcW && dstH == srcH) || dstW > srcW * kMaxMagnification || dstH > srcH * kMaxMagnification ||
	    dstW * kMaxMagnification < srcW || dstH * kMaxMagnification < srcH)
		return false;
	const std::int64_t t0 = esp_timer_get_time();
	const Resampled img = scaled(src, srcW, srcH, dstW, dstH, tintColor, tint);
	if (!img.pixels) return false;
	const int ix = vx + img.cropX, iy = vy + img.cropY;
	const bool ok = detail::finish(img.pixels, img.width, img.height, ix, iy + 1, p, x, row0 + 1, w, h - 2, kSwap);
	if (ok) {
		for (const int r : {0, h - 1})
			detail::rowFromScratch(detail::row(p, row0 + r) + x, img.pixels + static_cast<std::size_t>(iy + r) * img.width + ix, w);
		stats().scales++;
	}
	return detail::timed(ok, t0, static_cast<std::size_t>(w) * h);
}

// As scale, for a visible part of the image (a canvas shown scaled whose
// changed region is redrawn): the image is resampled only as far as the part
// needs, not whole. The scaler's filter phase follows where its source block
// starts (a block started on a later macro block comes out a step off the
// whole image's pixels), so the job always starts at the image's origin and is
// the whole-image job cut short: one macro block past the part, so the filter
// across the cut stays out of what is copied. A two-pass ratio, or a part that
// needs (nearly) all of the image, is left to scale.
inline bool scaleRegion(const Picture &p, int x, int row0, const pixel::native_t *src, int srcW, int srcH, int dstW, int dstH, int vx,
                        int vy, int w, int h)
{
	if (dstW <= srcW || dstH <= srcH || dstW > srcW * kMaxMagnification || dstH > srcH * kMaxMagnification) return false;
	const AxisPlan ax = planAxis(srcW, dstW);
	const AxisPlan ay = planAxis(srcH, dstH);
	if (!ax.ok() || !ay.ok() || ax.twoPass() || ay.twoPass()) return scale(p, x, row0, src, srcW, srcH, dstW, dstH, vx, vy, w, h);
	static const int mb = ppa_ll_srm_get_mb_size(PPA_LL_GET_HW) == PPA_LL_SRM_MB_SIZE_16_16 ? 16 : 32;
	const int frag = PPA_LL_SRM_SCALING_FRAG_MAX;
	// The part in the resampled image's pixels, and the macro blocks under it.
	const int ix0 = vx + ax.crop(dstW), iy0 = vy + ay.crop(dstH);
	const int outX = mb * ax.k1 / frag, outY = mb * ay.k1 / frag;
	if (outX <= 0 || outY <= 0) return false;
	const int bx0 = 0, by0 = 0;
	const int bx1 = std::min((srcW + mb - 1) / mb, (ix0 + w - 1) / outX + 2);
	const int by1 = std::min((srcH + mb - 1) / mb, (iy0 + h - 1) / outY + 2);
	const int sx = bx0 * mb, sy = by0 * mb;
	const int sw = std::min(srcW, bx1 * mb) - sx, sh = std::min(srcH, by1 * mb) - sy;
	if (sw <= 0 || sh <= 0) return false;
	if (static_cast<long long>(sw) * sh * 4 >= static_cast<long long>(srcW) * srcH * 3)
		return scale(p, x, row0, src, srcW, srcH, dstW, dstH, vx, vy, w, h);
	const int ow = detail::srmOut(sw, ax.k1), oh = detail::srmOut(sh, ay.k1);
	const int ox = bx0 * outX, oy = by0 * outY;
	const int cx = ix0 - ox, cy = iy0 - oy;
	if (cx < 0 || cy < 0 || cx + w > ow || cy + h > oh) return scale(p, x, row0, src, srcW, srcH, dstW, dstH, vx, vy, w, h);
	const std::int64_t t0 = esp_timer_get_time();
	std::size_t bytes = 0;
	pixel::native_t *s1 = detail::scratch(0, static_cast<std::size_t>(ow) * oh, &bytes);
	if (!s1 || !detail::srm(src, srcW, srcH, sx, sy, sw, sh, kSwap, s1, bytes, ow, oh, 0, 0, ax.k1, ay.k1, false)) {
		stats().failed++;
		return false;
	}
	bool ok = true;
	if (h > 2) ok = detail::finish(s1, ow, oh, cx, cy + 1, p, x, row0 + 1, w, h - 2, kSwap);
	if (ok) {
		for (const int r : {0, h - 1})
			detail::rowFromScratch(detail::row(p, row0 + r) + x, s1 + static_cast<std::size_t>(cy + r) * ow + cx, w);
		stats().scales++;
	}
	return detail::timed(ok, t0, static_cast<std::size_t>(w) * h);
}


}  // namespace gea::framework::graphics::canvas_hw

#endif  // GEA_CANVAS_HW
