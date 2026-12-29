// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <type_traits>
#include <utility>

// PIE (Processor Instruction Extensions) vector kernels for per-frame byte-grid
// effects, of the ESP32-S3 (1) and of the ESP32-S31 (2). Every other target
// compiles the scalar loop, which is also the reference the vector path must
// match bit for bit.
#if (defined(__XTENSA__) || defined(__riscv)) && __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif
#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define GEA_HOST_SIMD_PIE 1
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#elif defined(CONFIG_IDF_TARGET_ESP32S31) && defined(__riscv)
#define GEA_HOST_SIMD_PIE 2
#include "esp_attr.h"
#else
#define GEA_HOST_SIMD_PIE 0
#endif
#if GEA_HOST_SIMD_PIE
// A program runs from flash through 32 KB of cache that both cores share, and
// 32 bytes that are not in it take 1.6 microseconds. A painter calls these
// kernels for every few rows of every frame, so they would keep pushing its own
// loops and the other core's work out. Only the ones a program uses end up in
// on-chip memory. The compiler refuses to place two instances of one template,
// so those are written out as functions of their own.
#define GEA_SIMD_HOT IRAM_ATTR
#else
#define GEA_SIMD_HOT
#endif

// The program's own arrays, for the one method here that makes one. It is a
// template, so nothing asks for their definitions before the program does.
namespace gea {
template <typename T> class TypedArray;
class ArrayBuffer;
template <typename T> struct Ref;
template <typename T, typename... Arguments> inline Ref<T> makeRef(Arguments&&... arguments);
}  // namespace gea

#ifdef ESP_PLATFORM
// A display that can spare on-chip RAM defines these (see esp32/display.cpp).
extern "C" void *gea_fast_memory_take(std::size_t bytes) __attribute__((weak));
extern "C" void gea_fast_memory_give(void *block) __attribute__((weak));
#endif

namespace gea::host::simd {

inline constexpr int kMaxWindows = 8;

inline void sumWindowsRowScalar(std::uint8_t *dst, const std::uint8_t *const *rows, int windows, int count, int multiplier,
                                int shift) {
  for (int x = 0; x < count; ++x) {
    int sum = 0;
    for (int k = 0; k < windows; ++k) sum += rows[k][x];
    const int value = (sum * multiplier) >> shift;
    dst[x] = static_cast<std::uint8_t>(value < 255 ? value : 255);
  }
}

#if GEA_HOST_SIMD_PIE == 1
// Turns this core's interrupts off up to the level FreeRTOS uses, and back to
// how they were. FreeRTOS's own pair ends in a call into the mask ROM, which is
// felt with thousands of short runs in every frame.
[[gnu::always_inline]] inline unsigned maskInterrupts() {
  unsigned state;
  asm volatile("rsil %0, 3" : "=a"(state) : : "memory");
  return state;
}

[[gnu::always_inline]] inline void unmaskInterrupts(unsigned state) {
  asm volatile("wsr.ps %0\nrsync" : : "a"(state) : "memory");
}

// 16 cells per group: each window's 16 source bytes come from two aligned
// loads joined by EE.SRC.Q (sources sit at any byte offset), are widened to
// u16 by zipping with zero and accumulated with saturating s16 adds. The sum
// is then scaled by `multiplier >> SAR`, clamped to 255 and narrowed back by
// keeping the low bytes. `dst` must be 16-byte aligned; each source read
// reaches up to 31 bytes past its group's start.
//
// q registers have been seen corrupted by a mid-kernel preemption (rgb_panel's
// blend kernel), so the block runs with this core's interrupts masked; a row is
// a few microseconds.
inline void sumWindowsGroupsPie(std::uint8_t *dst, const std::uint8_t **rows, int windows, int groups, int multiplier, int shift) {
  alignas(16) std::uint16_t constants[2] = {static_cast<std::uint16_t>(multiplier), 255};
  const std::uint16_t *limit = constants + 1;
  int column = 0;
  const std::uint8_t **cursor;
  const std::uint8_t *source;
  int remaining;
  const unsigned interrupts = maskInterrupts();
  asm volatile(
      "wsr.sar %[shift]\n"
      "ee.vldbc.16 q6, %[constants]\n"
      "ee.vldbc.16 q7, %[limit]\n"
      "loopnez %[groups], 3f\n"
      "ee.zero.q q4\n"
      "ee.zero.q q5\n"
      "mov %[cursor], %[rows]\n"
      "mov %[remaining], %[windows]\n"
      "2:\n"
      "l32i %[source], %[cursor], 0\n"
      "add %[source], %[source], %[column]\n"
      "ee.ld.128.usar.ip q0, %[source], 16\n"
      "ee.ld.128.usar.ip q1, %[source], 0\n"
      "ee.src.q q2, q0, q1\n"
      "ee.zero.q q3\n"
      "ee.vzip.8 q2, q3\n"
      "ee.vadds.s16 q4, q4, q2\n"
      "ee.vadds.s16 q5, q5, q3\n"
      "addi %[cursor], %[cursor], 4\n"
      "addi %[remaining], %[remaining], -1\n"
      "bnez %[remaining], 2b\n"
      "ee.vmul.s16 q4, q4, q6\n"
      "ee.vmul.s16 q5, q5, q6\n"
      "ee.vmin.s16 q4, q4, q7\n"
      "ee.vmin.s16 q5, q5, q7\n"
      "ee.vunzip.8 q4, q5\n"
      "ee.vst.128.ip q4, %[dst], 16\n"
      "addi %[column], %[column], 16\n"
      "3:\n"
      : [dst] "+&r"(dst), [column] "+&r"(column), [cursor] "=&r"(cursor), [source] "=&r"(source), [remaining] "=&r"(remaining)
      : [rows] "r"(rows), [windows] "r"(windows), [groups] "r"(groups), [shift] "r"(shift), [constants] "r"(constants),
        [limit] "r"(limit)
      : "memory");
  unmaskInterrupts(interrupts);
}
#endif

// Whether start + (rows - 1) * stride + width <= length, without overflowing.
inline bool spanFits(std::size_t start, std::size_t stride, int rows, int width, std::size_t length) {
  if (start > length) return false;
  std::size_t room = length - start;
  if (static_cast<std::size_t>(width) > room) return false;
  room -= static_cast<std::size_t>(width);
  const std::size_t steps = static_cast<std::size_t>(rows - 1);
  return steps == 0 || stride == 0 || steps <= room / stride;
}

// dst[dstStart + r*dstStride + x] =
//   min(255, ((Σ_k src[offsets[k] + r*srcStride + x]) * multiplier) >> shift)
// for r in [0, rows), x in [0, width). Any read or write outside the arrays
// makes the whole call a no-op rather than a partial write.
inline void sumWindowsU8(std::uint8_t *dst, std::size_t dstLength, int dstStart, int dstStride, const std::uint8_t *src,
                         std::size_t srcLength, const std::int32_t *offsets, std::size_t offsetsLength, int windows, int srcStride,
                         int width, int rows, int multiplier, int shift) {
  if (!dst || !src || !offsets || windows <= 0 || windows > kMaxWindows || static_cast<std::size_t>(windows) > offsetsLength) return;
  if (width <= 0 || rows <= 0 || multiplier < 0 || shift < 0 || shift > 30 || dstStart < 0 || dstStride < 0 || srcStride < 0) return;
  if (!spanFits(static_cast<std::size_t>(dstStart), static_cast<std::size_t>(dstStride), rows, width, dstLength)) return;
  for (int k = 0; k < windows; ++k) {
    if (offsets[k] < 0 || !spanFits(static_cast<std::size_t>(offsets[k]), static_cast<std::size_t>(srcStride), rows, width, srcLength)) return;
  }
#if GEA_HOST_SIMD_PIE == 1
  // Sums stay in s16 lanes and the scaled value must not overflow one before
  // the clamp; outside that range the scalar loop is exact.
  const bool vector = multiplier <= 32767 && ((windows * 255 * multiplier) >> shift) <= 32767;
#endif
  const std::uint8_t *rowSources[kMaxWindows];
  for (int r = 0; r < rows; ++r) {
    std::uint8_t *out = dst + dstStart + static_cast<std::ptrdiff_t>(r) * dstStride;
    for (int k = 0; k < windows; ++k) rowSources[k] = src + offsets[k] + static_cast<std::ptrdiff_t>(r) * srcStride;
    int count = width;
#if GEA_HOST_SIMD_PIE == 1
    if (vector && count >= 32) {
      const int head = static_cast<int>((16 - (reinterpret_cast<std::uintptr_t>(out) & 15u)) & 15u);
      sumWindowsRowScalar(out, rowSources, windows, head, multiplier, shift);
      out += head;
      count -= head;
      for (int k = 0; k < windows; ++k) rowSources[k] += head;
      int groups = count >> 4;
      // The last group's loads reach 31 bytes past its start; keep them inside
      // every source array by leaving trailing groups to the scalar tail.
      std::ptrdiff_t slack = static_cast<std::ptrdiff_t>(srcLength);
      for (int k = 0; k < windows; ++k) {
        const std::ptrdiff_t room = static_cast<std::ptrdiff_t>(srcLength) - (rowSources[k] - src);
        if (room < slack) slack = room;
      }
      while (groups > 0 && static_cast<std::ptrdiff_t>(groups - 1) * 16 + 32 > slack) --groups;
      if (groups > 0) {
        sumWindowsGroupsPie(out, rowSources, windows, groups, multiplier, shift);
        out += groups * 16;
        count -= groups * 16;
        for (int k = 0; k < windows; ++k) rowSources[k] += groups * 16;
      }
    }
#endif
    sumWindowsRowScalar(out, rowSources, windows, count, multiplier, shift);
  }
}


// ---------------------------------------------------------------------------
// Kernels over runs of 16-bit values.
//
// Every kernel has an exact scalar form; the vector form handles the groups of
// eight that start on a 16-byte boundary and must agree with it to the last bit.

// Lanes [start, start + count) lie inside an array of `length`.
inline bool runFits(int start, int count, std::size_t length) {
  return start >= 0 && count >= 0 && static_cast<std::size_t>(start) <= length &&
         static_cast<std::size_t>(count) <= length - static_cast<std::size_t>(start);
}

inline bool alignedTo16(const void *pointer) { return (reinterpret_cast<std::uintptr_t>(pointer) & 15u) == 0; }

#if GEA_HOST_SIMD_PIE == 1
// The q registers do not survive a preemption, so a kernel runs with this
// core's interrupts masked, for no more than this many groups at a time.
inline constexpr int kMaskedGroups = 48;

template <typename Body>
[[gnu::always_inline]] inline void inMaskedRuns(int groups, Body body) {
  while (groups > 0) {
    const int run = groups < kMaskedGroups ? groups : kMaskedGroups;
    const unsigned interrupts = maskInterrupts();
    body(run);
    unmaskInterrupts(interrupts);
    groups -= run;
  }
}
#endif

// Weaves planes of samples back into rows, eight samples of each at a time:
//   out[outStart + r*outRow + (g*8 + i)*planes + p] = lanes[start + r*row + g*step + p*skip + i]
// for r < rows, g < groups, p < planes and i < 8.
template <typename Out>
[[gnu::always_inline]] inline void interleaveTo(Out *out, std::size_t outLength, int outStart, int outRow, const std::int16_t *lanes,
                                                std::size_t length, int start, int row, int step, int skip, int planes, int groups,
                                                int rows) {
  if (planes <= 0 || planes > 16 || groups <= 0 || rows <= 0) return;
  if (outStart < 0 || outRow < 0 || start < 0 || row < 0 || step < 0 || skip < 0) return;
  const std::size_t outEnd = static_cast<std::size_t>(outStart) + static_cast<std::size_t>(rows - 1) * outRow +
                             static_cast<std::size_t>(groups) * 8 * planes;
  const std::size_t inEnd = static_cast<std::size_t>(start) + static_cast<std::size_t>(rows - 1) * row +
                            static_cast<std::size_t>(groups - 1) * step + static_cast<std::size_t>(planes - 1) * skip + 8;
  if (outEnd > outLength || inEnd > length) return;
  for (int r = 0; r < rows; ++r) {
    const std::int16_t *from = lanes + start + r * row;
    Out *o = out + outStart + r * outRow;
#if GEA_HOST_SIMD_PIE
    // Two samples of three planes at a time make three whole words.
    if constexpr (sizeof(Out) == 2) {
      if (planes == 3 && (reinterpret_cast<std::uintptr_t>(o) & 3u) == 0) {
        using Word [[gnu::may_alias]] = std::uint32_t;
        auto *word = reinterpret_cast<Word *>(o);
        for (int g = 0; g < groups; ++g, from += step) {
          const std::int16_t *a = from;
          const std::int16_t *b = a + skip;
          const std::int16_t *c = b + skip;
          for (int n = 0; n < 4; ++n) {
            const std::uint32_t a0 = static_cast<std::uint16_t>(a[0]), b0 = static_cast<std::uint16_t>(b[0]);
            const std::uint32_t c0 = static_cast<std::uint16_t>(c[0]), a1 = static_cast<std::uint16_t>(a[1]);
            const std::uint32_t b1 = static_cast<std::uint16_t>(b[1]), c1 = static_cast<std::uint16_t>(c[1]);
            word[0] = a0 | b0 << 16;
            word[1] = c0 | a1 << 16;
            word[2] = b1 | c1 << 16;
            word += 3;
            a += 2;
            b += 2;
            c += 2;
          }
        }
        continue;
      }
    }
#endif
    for (int g = 0; g < groups; ++g, from += step) {
      for (int i = 0; i < 8; ++i) {
        for (int p = 0; p < planes; ++p) *o++ = static_cast<Out>(from[p * skip + i]);
      }
    }
  }
}

#define GEA_SIMD_INTERLEAVE(OUT)                                                                                                   \
  GEA_SIMD_HOT inline void interleave(OUT *out, std::size_t outLength, int outStart, int outRow, const std::int16_t *lanes,        \
                                      std::size_t length, int start, int row, int step, int skip, int planes, int groups,          \
                                      int rows) {                                                                                  \
    interleaveTo(out, outLength, outStart, outRow, lanes, length, start, row, step, skip, planes, groups, rows);                   \
  }
GEA_SIMD_INTERLEAVE(std::int8_t)
GEA_SIMD_INTERLEAVE(std::uint8_t)
GEA_SIMD_INTERLEAVE(std::int16_t)
GEA_SIMD_INTERLEAVE(std::uint16_t)
#undef GEA_SIMD_INTERLEAVE

// The mask keeps a channel's lowest bit out of its neighbour when halving.
inline constexpr int kChannels565 = 0xf7de;
inline constexpr int kWholeLane = 0xfffe;

// `ups` marks the lowest bit of the channels that round up.
inline int averageOf(int p, int q, int halves, int ups) { return (p & q) + (((p ^ q) & halves) >> 1) + ((p ^ q) & ups); }

#if GEA_HOST_SIMD_PIE == 1
#define GEA_SIMD_LOAD(q, spare, pointer)                                                                                          \
  if constexpr (Level) {                                                                                                         \
    asm volatile("ee.vld.128.ip " q ", %[p], 16\n" : [p] "+&r"(pointer) : : "memory");                                           \
  } else {                                                                                                                       \
    asm volatile("ee.ld.128.usar.ip " q ", %[p], 16\nee.vld.128.ip " spare ", %[p], 0\nee.src.q " q ", " q ", " spare "\n"       \
                 : [p] "+&r"(pointer)                                                                                            \
                 :                                                                                                               \
                 : "memory");                                                                                                    \
  }

// The average of p and q, where the lanes q7 marks round up. With the sign bit
// flipped the saturating sums cannot saturate, and the constant that flips it
// also halves, as SAR is 16.
#define GEA_SIMD_AVERAGE(out, p, q, halves, up)                                                                                   \
  "ee.xorq " halves ", " p ", " q "\n"                                                                                           \
  "ee.andq " out ", " p ", " q "\n"                                                                                              \
  "ee.andq " up ", " halves ", q7\n"                                                                                             \
  "ee.andq " halves ", " halves ", q5\n"                                                                                         \
  "ee.vmul.u16 " halves ", " halves ", q6\n"                                                                                     \
  "ee.xorq " out ", " out ", q6\n"                                                                                               \
  "ee.vadds.s16 " out ", " out ", " up "\n"                                                                                      \
  "ee.vadds.s16 " out ", " out ", " halves "\n"                                                                                  \
  "ee.xorq " out ", " out ", q6\n"

// `Between`: the two rows differ. `Level`: both start on a 16-byte boundary.
// `ups`: which of two neighbouring lanes round up, one in either half.
template <bool Between, bool Level>
[[gnu::always_inline]] inline void enlargePie(std::uint16_t *to, const std::uint16_t *a, const std::uint16_t *b, int halves,
                                              std::uint32_t ups, int groups) {
  const std::uint32_t constants[3] = {ups, static_cast<std::uint32_t>(halves), 0x8000};
  const int half = 16;
  const int two = 2;
  while (groups > 0) {
    const int run = groups < kMaskedGroups ? groups : kMaskedGroups;
    const std::uint32_t *c = constants;
    const unsigned interrupts = maskInterrupts();
    asm volatile(
        "ee.vldbc.32.ip q7, %[c], 4\n"
        "ee.vldbc.16.ip q5, %[c], 4\n"
        "ee.vldbc.16.ip q6, %[c], 4\n"
        "wsr.sar %[half]\n"
        : [c] "+&r"(c)
        : [half] "r"(half)
        : "memory");
    // One group ahead, so that the last pixel of a group has its neighbour.
    GEA_SIMD_LOAD("q0", "q4", a);
    if constexpr (Between) {
      GEA_SIMD_LOAD("q1", "q4", b);
      asm volatile(GEA_SIMD_AVERAGE("q3", "q0", "q1", "q2", "q4") "ee.orq q0, q3, q3\n" : : : "memory");
    }
    for (int n = 0; n < run; ++n) {
      GEA_SIMD_LOAD("q1", "q4", a);
      if constexpr (Between) {
        GEA_SIMD_LOAD("q3", "q4", b);
        asm volatile(GEA_SIMD_AVERAGE("q1", "q1", "q3", "q2", "q4") : : : "memory");
      }
      asm volatile(
          "wur.sar_byte %[two]\n"
          "ee.src.q q2, q0, q1\n" GEA_SIMD_AVERAGE("q2", "q0", "q2", "q3", "q4")
          "ee.vzip.16 q0, q2\n"
          "ee.vst.128.ip q0, %[to], 16\n"
          "ee.vst.128.ip q2, %[to], 16\n"
          "ee.orq q0, q1, q1\n"
          : [to] "+&r"(to)
          : [two] "r"(two)
          : "memory");
    }
    unmaskInterrupts(interrupts);
    // The next run starts by loading this group again.
    a -= 8;
    b -= 8;
    groups -= run;
  }
}
#elif GEA_HOST_SIMD_PIE == 2
// FreeRTOS saves the vectors of whoever it preempts here, so nothing masks
// interrupts. Vectors go through the registers a short instruction reaches.
#define GEA_SIMD_LOAD(q, spare, pointer)                                                                                          \
  if constexpr (Level) {                                                                                                         \
    asm volatile("esp.vld.128.ip " q ", %[p], 16\n" : [p] "+cr"(pointer) : : "memory");                                          \
  } else {                                                                                                                       \
    asm volatile("esp.ld.128.usar.ip " q ", %[p], 16\nesp.ld.128.usar.ip " spare ", %[p], 0\nesp.src.q " q ", " q ", " spare "\n" \
                 : [p] "+cr"(pointer)                                                                                            \
                 :                                                                                                               \
                 : "memory");                                                                                                    \
  }

// The average of p and q, where the lanes q7 marks round up. A product with q6
// halves, as SAR is 16.
#define GEA_SIMD_AVERAGE(out, p, q, halves, up)                                                                                   \
  "esp.xorq " halves ", " p ", " q "\n"                                                                                          \
  "esp.andq " out ", " p ", " q "\n"                                                                                             \
  "esp.andq " up ", " halves ", q7\n"                                                                                            \
  "esp.andq " halves ", " halves ", q5\n"                                                                                        \
  "esp.vmul.u16 " halves ", " halves ", q6\n"                                                                                    \
  "esp.vadd.u16 " out ", " out ", " up "\n"                                                                                      \
  "esp.vadd.u16 " out ", " out ", " halves "\n"

template <bool Between, bool Level>
[[gnu::always_inline]] inline void enlargePie(std::uint16_t *to, const std::uint16_t *a, const std::uint16_t *b, int halves,
                                              std::uint32_t ups, int groups) {
  const std::uint32_t constants[3] = {ups, static_cast<std::uint32_t>(halves), 0x8000};
  const std::uint32_t *c = constants;
  const int half = 16;
  const int two = 2;
  asm volatile(
      "esp.vldbc.32.ip q7, %[c], 4\n"
      "esp.vldbc.16.ip q5, %[c], 4\n"
      "esp.vldbc.16.ip q6, %[c], 4\n"
      "esp.movx.w.sar %[half]\n"
      : [c] "+cr"(c)
      : [half] "cr"(half)
      : "memory");
  // One group ahead, so that the last pixel of a group has its neighbour.
  GEA_SIMD_LOAD("q0", "q4", a);
  if constexpr (Between) {
    GEA_SIMD_LOAD("q1", "q4", b);
    asm volatile(GEA_SIMD_AVERAGE("q3", "q0", "q1", "q2", "q4") "esp.orq q0, q3, q3\n" : : : "memory");
  }
  for (; groups > 0; --groups) {
    GEA_SIMD_LOAD("q1", "q4", a);
    if constexpr (Between) {
      GEA_SIMD_LOAD("q3", "q4", b);
      asm volatile(GEA_SIMD_AVERAGE("q1", "q1", "q3", "q2", "q4") : : : "memory");
    }
    asm volatile(
        "esp.movx.w.sar.bytes %[two]\n"
        "esp.src.q q2, q0, q1\n" GEA_SIMD_AVERAGE("q2", "q0", "q2", "q3", "q4")
        "esp.vzip.16 q0, q2\n"
        "esp.vst.128.ip q0, %[to], 16\n"
        "esp.vst.128.ip q2, %[to], 16\n"
        "esp.orq q0, q1, q1\n"
        : [to] "+cr"(to)
        : [two] "cr"(two)
        : "memory");
  }
}
#endif

#if GEA_HOST_SIMD_PIE
[[gnu::noinline]] GEA_SIMD_HOT inline void enlargeSameLevel(std::uint16_t *to, const std::uint16_t *a, const std::uint16_t *b, int halves,
                                                            std::uint32_t ups, int groups) {
  enlargePie<false, true>(to, a, b, halves, ups, groups);
}
[[gnu::noinline]] GEA_SIMD_HOT inline void enlargeSame(std::uint16_t *to, const std::uint16_t *a, const std::uint16_t *b, int halves,
                                                       std::uint32_t ups, int groups) {
  enlargePie<false, false>(to, a, b, halves, ups, groups);
}
[[gnu::noinline]] GEA_SIMD_HOT inline void enlargeBetweenLevel(std::uint16_t *to, const std::uint16_t *a, const std::uint16_t *b, int halves,
                                                               std::uint32_t ups, int groups) {
  enlargePie<true, true>(to, a, b, halves, ups, groups);
}
[[gnu::noinline]] GEA_SIMD_HOT inline void enlargeBetween(std::uint16_t *to, const std::uint16_t *a, const std::uint16_t *b, int halves,
                                                          std::uint32_t ups, int groups) {
  enlargePie<true, false>(to, a, b, halves, ups, groups);
}
#endif

GEA_SIMD_HOT inline void enlargeScalar(std::uint16_t *out, const std::uint16_t *a, const std::uint16_t *b, int halves, int from,
                                       int count) {
  if (from >= count) return;
  const int lowest = ~halves & 0xffff;
  int ups = (from & 1) == (a == b ? 0 : 1) ? lowest : 0;
  int here = averageOf(a[from], b[from], halves, ups);
  for (int i = from; i < count; ++i) {
    const int next = averageOf(a[i + 1], b[i + 1], halves, ups ^ lowest);
    out[i * 2] = static_cast<std::uint16_t>(here);
    out[i * 2 + 1] = static_cast<std::uint16_t>(averageOf(here, next, halves, ups));
    ups ^= lowest;
    here = next;
  }
}

// Doubles a row that lies between two rows of `from`: the pair averaged, then
// with the average of its neighbours after each value. Averages round up and
// down in turn: rounding a whole row one way draws lines into dithered pictures.
// Between two rows every second value starts by rounding down, on a row itself
// by rounding up. Reads count + 1 values of each row; both starts may be the same.
GEA_SIMD_HOT inline void enlarge(std::uint16_t *out, std::size_t outLength, int outStart, const std::uint16_t *from, std::size_t length,
                                 int above, int below, int count, int halves) {
  if (count <= 0 || count > (1 << 20)) return;
  if (!runFits(outStart, count * 2, outLength) || !runFits(above, count + 1, length) || !runFits(below, count + 1, length)) return;
  std::uint16_t *o = out + outStart;
  const std::uint16_t *a = from + above;
  const std::uint16_t *b = from + below;
  int done = 0;
#if GEA_HOST_SIMD_PIE
  const auto offset = reinterpret_cast<std::uintptr_t>(o) & 15u;
  if ((offset & 3) == 0) {
    const int lead = static_cast<int>((16 - offset) & 15u) >> 2;
    // The loop loads one group ahead, and an unaligned load takes the whole
    // block that holds its last lane: up to sixteen lanes past the last group.
    // Where the array ends sooner, the last groups are left to plain code.
    const std::size_t first = static_cast<std::size_t>(above > below ? above : below) + static_cast<std::size_t>(lead);
    const int whole = (count - lead) >> 3;
    const int groups = first + static_cast<std::size_t>(whole) * 8 + 16 <= length ? whole : (count - lead - 8) >> 3;
    if (groups > 0) {
      enlargeScalar(o, a, b, halves, 0, lead);
      const bool level = alignedTo16(a + lead) && alignedTo16(b + lead);
      std::uint16_t *to = o + lead * 2;
      const std::uint32_t lowest = ~static_cast<std::uint32_t>(halves) & 0xffff;
      const std::uint32_t ups = (lead & 1) == (a == b ? 0 : 1) ? lowest : lowest << 16;
      if (a == b) {
        if (level) enlargeSameLevel(to, a + lead, b + lead, halves, ups, groups);
        else enlargeSame(to, a + lead, b + lead, halves, ups, groups);
      } else {
        if (level) enlargeBetweenLevel(to, a + lead, b + lead, halves, ups, groups);
        else enlargeBetween(to, a + lead, b + lead, halves, ups, groups);
      }
      done = lead + groups * 8;
    }
  }
#endif
  enlargeScalar(o, a, b, halves, done, count);
}

// One RGB565 pixel over another; `opacity` is of 32.
inline int blendPixel565(int below, int over, int opacity) {
  const int red = (below >> 11) + ((((over >> 11) - (below >> 11)) * opacity) >> 5);
  const int green = ((below >> 5) & 63) + (((((over >> 5) & 63) - ((below >> 5) & 63)) * opacity) >> 5);
  const int blue = (below & 31) + ((((over & 31) - (below & 31)) * opacity) >> 5);
  return red << 11 | green << 5 | blue;
}

#if GEA_HOST_SIMD_PIE == 1
template <bool Level>
[[gnu::always_inline]] inline void blendPie(std::uint16_t *out, const std::uint16_t *over, const std::uint16_t *opacity, int groups) {
  // Shifting right by eleven through a product: times 64 is a shift by five.
  static constexpr std::uint16_t constants[6] = {1, 0x07e0, 64, 31, 32, 2048};
  const std::uint16_t *to = out;
  inMaskedRuns(groups, [&](int run) __attribute__((always_inline)) {
    const int five = 5;
    const int eleven = 11;
    const int none = 0;
    for (int n = 0; n < run; ++n) {
      const std::uint16_t *c = constants;
      GEA_SIMD_LOAD("q1", "q7", over);
      asm volatile("ee.vld.128.ip q0, %[to], 16\nwsr.sar %[eleven]\n" : [to] "+&r"(to) : [eleven] "r"(eleven) : "memory");
      asm volatile(
          "ee.vldbc.16.ip q7, %[c], 2\n"
          "ee.vmul.u16 q2, q0, q7\n"
          "ee.vmul.u16 q3, q1, q7\n"
          "ee.vldbc.16.ip q7, %[c], 2\n"
          "ee.andq q4, q0, q7\n"
          "ee.andq q5, q1, q7\n"
          "ee.vldbc.16.ip q7, %[c], 2\n"
          "ee.vsubs.s16 q3, q3, q2\n"
          "ee.vmul.u16 q4, q4, q7\n"
          "ee.vmul.u16 q5, q5, q7\n"
          "ee.vldbc.16.ip q7, %[c], 2\n"
          "ee.andq q0, q0, q7\n"
          "ee.andq q1, q1, q7\n"
          "ee.vsubs.s16 q5, q5, q4\n"
          "ee.vsubs.s16 q1, q1, q0\n"
          : [c] "+&r"(c)
          :
          : "memory");
      GEA_SIMD_LOAD("q6", "q7", opacity);
      asm volatile(
          "wsr.sar %[five]\n"
          "ee.vmul.s16 q3, q3, q6\n"
          "ee.vmul.s16 q5, q5, q6\n"
          "ee.vmul.s16 q1, q1, q6\n"
          "ee.vldbc.16.ip q6, %[c], 2\n"
          "ee.vldbc.16.ip q7, %[c], 2\n"
          "ee.vadds.s16 q2, q2, q3\n"
          "ee.vadds.s16 q4, q4, q5\n"
          "ee.vadds.s16 q0, q0, q1\n"
          "wsr.sar %[none]\n"
          "ee.vmul.u16 q4, q4, q6\n"
          "ee.vmul.u16 q2, q2, q7\n"
          "ee.orq q0, q0, q4\n"
          "ee.orq q0, q0, q2\n"
          "ee.vst.128.ip q0, %[out], 16\n"
          : [c] "+&r"(c), [out] "+&r"(out)
          : [five] "r"(five), [none] "r"(none)
          : "memory");
    }
  });
}
#elif GEA_HOST_SIMD_PIE == 2
template <bool Level>
[[gnu::always_inline]] inline void blendPie(std::uint16_t *out, const std::uint16_t *over, const std::uint16_t *opacity, int groups) {
  // As above: times 64 is a shift by five there.
  static constexpr std::uint16_t constants[6] = {1, 0x07e0, 64, 31, 32, 2048};
  const std::uint16_t *to = out;
  const int five = 5;
  const int eleven = 11;
  const int none = 0;
  for (; groups > 0; --groups) {
    const std::uint16_t *c = constants;
    GEA_SIMD_LOAD("q1", "q7", over);
    asm volatile(
        "esp.vld.128.ip q0, %[to], 16\n"
        "esp.movx.w.sar %[eleven]\n"
        "esp.vldbc.16.ip q7, %[c], 2\n"
        "esp.vmul.u16 q2, q0, q7\n"
        "esp.vmul.u16 q3, q1, q7\n"
        "esp.vldbc.16.ip q7, %[c], 2\n"
        "esp.andq q4, q0, q7\n"
        "esp.andq q5, q1, q7\n"
        "esp.vldbc.16.ip q7, %[c], 2\n"
        "esp.vsub.s16 q3, q3, q2\n"
        "esp.vmul.u16 q4, q4, q7\n"
        "esp.vmul.u16 q5, q5, q7\n"
        "esp.vldbc.16.ip q7, %[c], 2\n"
        "esp.andq q0, q0, q7\n"
        "esp.andq q1, q1, q7\n"
        "esp.vsub.s16 q5, q5, q4\n"
        "esp.vsub.s16 q1, q1, q0\n"
        : [to] "+cr"(to), [c] "+cr"(c)
        : [eleven] "cr"(eleven)
        : "memory");
    GEA_SIMD_LOAD("q6", "q7", opacity);
    asm volatile(
        "esp.movx.w.sar %[five]\n"
        "esp.vmul.s16 q3, q3, q6\n"
        "esp.vmul.s16 q5, q5, q6\n"
        "esp.vmul.s16 q1, q1, q6\n"
        "esp.vldbc.16.ip q6, %[c], 2\n"
        "esp.vldbc.16.ip q7, %[c], 2\n"
        "esp.vadd.s16 q2, q2, q3\n"
        "esp.vadd.s16 q4, q4, q5\n"
        "esp.vadd.s16 q0, q0, q1\n"
        "esp.movx.w.sar %[none]\n"
        "esp.vmul.u16 q4, q4, q6\n"
        "esp.vmul.u16 q2, q2, q7\n"
        "esp.orq q0, q0, q4\n"
        "esp.orq q0, q0, q2\n"
        "esp.vst.128.ip q0, %[out], 16\n"
        : [c] "+cr"(c), [out] "+cr"(out)
        : [five] "cr"(five), [none] "cr"(none)
        : "memory");
  }
}
#endif
#undef GEA_SIMD_AVERAGE
#undef GEA_SIMD_LOAD

#if GEA_HOST_SIMD_PIE
// Edges are narrow: most groups are all clear or all covered, and need no
// arithmetic. All three runs start on a 16-byte boundary.
[[gnu::noinline]] GEA_SIMD_HOT inline void blendLevel(std::uint16_t *out, const std::uint16_t *over, const std::uint16_t *opacity, int groups) {
  blendPie<true>(out, over, opacity, groups);
}
[[gnu::noinline]] GEA_SIMD_HOT inline void blendUnaligned(std::uint16_t *out, const std::uint16_t *over, const std::uint16_t *opacity, int groups) {
  blendPie<false>(out, over, opacity, groups);
}

GEA_SIMD_HOT inline void blendRuns(std::uint16_t *out, const std::uint16_t *over, const std::uint16_t *opacity, int groups) {
  using Word [[gnu::may_alias]] = std::uint32_t;
  constexpr std::uint32_t covered = 32u << 16 | 32u;
  // 0 when nothing shows, 1 when nothing shows through, 2 for the rest.
  const auto kind = [&](int group) {
    const Word *w = reinterpret_cast<const Word *>(opacity + group * 8);
    const std::uint32_t any = w[0] | w[1] | w[2] | w[3];
    if (any == 0) return 0;
    return any == covered && (w[0] & w[1] & w[2] & w[3]) == covered ? 1 : 2;
  };
  for (int group = 0; group < groups;) {
    const int here = kind(group);
    int end = group + 1;
    if (here == 1) {
      const Word *from = reinterpret_cast<const Word *>(over + group * 8);
      Word *to = reinterpret_cast<Word *>(out + group * 8);
      to[0] = from[0];
      to[1] = from[1];
      to[2] = from[2];
      to[3] = from[3];
    } else if (here == 2) {
      while (end < groups && kind(end) == 2) ++end;
      blendLevel(out + group * 8, over + group * 8, opacity + group * 8, end - group);
    }
    group = end;
  }
}
#endif

// Lays `count` RGB565 pixels over others, each with its own opacity of 32.
GEA_SIMD_HOT inline void blend565(std::uint16_t *out, std::size_t outLength, int outStart, const std::uint16_t *over,
                                  std::size_t overLength, int overStart, const std::uint16_t *opacity, std::size_t opacityLength,
                                  int opacityStart, int count) {
  if (!runFits(outStart, count, outLength) || !runFits(overStart, count, overLength) || !runFits(opacityStart, count, opacityLength))
    return;
  std::uint16_t *o = out + outStart;
  const std::uint16_t *a = over + overStart;
  const std::uint16_t *c = opacity + opacityStart;
  const auto scalar = [&](int from, int to) GEA_SIMD_HOT {
    for (int i = from; i < to; ++i) {
      const int part = c[i];
      if (part >= 32) o[i] = a[i];
      else if (part != 0) o[i] = static_cast<std::uint16_t>(blendPixel565(o[i], a[i], part));
    }
  };
  int done = 0;
#if GEA_HOST_SIMD_PIE
  const int lead = static_cast<int>((16 - (reinterpret_cast<std::uintptr_t>(o) & 15u)) & 15u) >> 1;
  const bool level = alignedTo16(a + lead) && alignedTo16(c + lead);
  // See `enlarge` about the last group of unaligned runs.
  const int groups = (count - lead - (level ? 0 : 8)) >> 3;
  if (groups > 0) {
    scalar(0, lead);
    if (level) blendRuns(o + lead, a + lead, c + lead, groups);
    else blendUnaligned(o + lead, a + lead, c + lead, groups);
    done = lead + groups * 8;
  }
#endif
  scalar(done, count);
}

}  // namespace gea::host::simd

namespace gea::host {

namespace simd {
// The program's typed array, whether the call site passes the array view
// itself or a handle to one; null for an absent handle.
template <typename Array>
auto *viewOf(const Array &array) {
  if constexpr (requires { array.data(); array.size(); }) {
    return &const_cast<Array &>(array);
  } else {
    return array ? &*array : nullptr;
  }
}

template <typename View>
std::int16_t *lanesOf(View *view) {
  static_assert(sizeof(*view->data()) == 2);
  return reinterpret_cast<std::int16_t *>(view->data());
}
}  // namespace simd

struct SimdFacade {
  // `Length` makes the runtime's types dependent: see their declarations.
  template <typename Length>
  auto lanes(const Length &length) const {
    using Array = gea::TypedArray<std::conditional_t<sizeof(Length) != 0, std::int16_t, void>>;
    const std::size_t count = length > 0 ? static_cast<std::size_t>(length) : 0;
#ifdef ESP_PLATFORM
    using Buffer = std::conditional_t<sizeof(Length) != 0, gea::ArrayBuffer, void>;
    const std::size_t bytes = count * sizeof(std::int16_t);
    if (void *block = gea_fast_memory_take && gea_fast_memory_give && count > 0 ? gea_fast_memory_take(bytes) : nullptr) {
      std::memset(block, 0, bytes);
      auto buffer = gea::makeRef<Buffer>(typename Buffer::Lent{}, static_cast<std::uint8_t *>(block), bytes, &gea_fast_memory_give);
      return gea::makeRef<Array>(Array::fromBuffer(std::move(buffer), 0, count));
    }
#endif
    return gea::makeRef<Array>(count);
  }

  // Typed-array arguments are bound by reference to the program's own views:
  // no copy, and no dependency here on the runtime that defines them. A view
  // is a window onto shared bytes, so writing through it is the JS semantics.
  template <typename Dst, typename Src, typename Offsets>
  void sumWindowsU8(const Dst &dstArray, double dstStart, double dstStride, const Src &srcArray, const Offsets &offsetsArray,
                    double windows, double srcStride, double width, double rows, double multiplier, double shift) const {
    auto *dst = simd::viewOf(dstArray);
    auto *src = simd::viewOf(srcArray);
    auto *offsets = simd::viewOf(offsetsArray);
    if (!dst || !src || !offsets) return;
    static_assert(sizeof(*dst->data()) == 1 && sizeof(*src->data()) == 1 && sizeof(*offsets->data()) == 4);
    simd::sumWindowsU8(reinterpret_cast<std::uint8_t *>(dst->data()), dst->size(), static_cast<int>(dstStart),
                       static_cast<int>(dstStride), reinterpret_cast<const std::uint8_t *>(src->data()), src->size(),
                       reinterpret_cast<const std::int32_t *>(offsets->data()), offsets->size(), static_cast<int>(windows),
                       static_cast<int>(srcStride), static_cast<int>(width), static_cast<int>(rows), static_cast<int>(multiplier),
                       static_cast<int>(shift));
  }

  template <typename Out, typename Lanes>
  void interleave(const Out &outArray, std::int32_t outStart, std::int32_t outRow, const Lanes &lanesArray, std::int32_t start,
                  std::int32_t row, std::int32_t step, std::int32_t skip, std::int32_t planes, std::int32_t groups, std::int32_t rows) const {
    auto *out = simd::viewOf(outArray);
    auto *lanes = simd::viewOf(lanesArray);
    if (!out || !lanes) return;
    simd::interleave(out->data(), out->size(), outStart, outRow, simd::lanesOf(lanes), lanes->size(), start, row, step, skip, planes, groups, rows);
  }

  template <typename Out, typename From>
  void enlarge565(const Out &outArray, std::int32_t outStart, const From &fromArray, std::int32_t above, std::int32_t below,
                  std::int32_t count) const {
    enlargeWith(outArray, outStart, fromArray, above, below, count, simd::kChannels565);
  }

  template <typename Out, typename From>
  void enlarge(const Out &outArray, std::int32_t outStart, const From &fromArray, std::int32_t above, std::int32_t below,
               std::int32_t count) const {
    enlargeWith(outArray, outStart, fromArray, above, below, count, simd::kWholeLane);
  }

  template <typename Out, typename Over, typename Opacity>
  void blend565(const Out &outArray, std::int32_t outStart, const Over &overArray, std::int32_t overStart, const Opacity &opacityArray,
                std::int32_t opacityStart, std::int32_t count) const {
    auto *out = simd::viewOf(outArray);
    auto *over = simd::viewOf(overArray);
    auto *opacity = simd::viewOf(opacityArray);
    if (!out || !over || !opacity) return;
    static_assert(sizeof(*out->data()) == 2 && sizeof(*over->data()) == 2 && sizeof(*opacity->data()) == 2);
    simd::blend565(reinterpret_cast<std::uint16_t *>(out->data()), out->size(), outStart,
                   reinterpret_cast<const std::uint16_t *>(over->data()), over->size(), overStart,
                   reinterpret_cast<const std::uint16_t *>(opacity->data()), opacity->size(), opacityStart, count);
  }

 private:
  template <typename Out, typename From>
  static void enlargeWith(const Out &outArray, std::int32_t outStart, const From &fromArray, std::int32_t above, std::int32_t below,
                          std::int32_t count, int halves) {
    auto *out = simd::viewOf(outArray);
    auto *from = simd::viewOf(fromArray);
    if (!out || !from) return;
    static_assert(sizeof(*out->data()) == 2 && sizeof(*from->data()) == 2);
    simd::enlarge(reinterpret_cast<std::uint16_t *>(out->data()), out->size(), outStart,
                  reinterpret_cast<const std::uint16_t *>(from->data()), from->size(), above, below, count, halves);
  }
};

inline constexpr SimdFacade Simd{};

}  // namespace gea::host
