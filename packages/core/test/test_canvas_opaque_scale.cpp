#include "canvas.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

int main() {
  using namespace gea::framework::graphics;
  pixel::ConstBlend565 table;
  for (int opacity : {1, 37, 128, 213, 254}) {
    for (auto fg : {pixel::fromRgb565(0), pixel::fromRgb565(0xf471)}) {
      table.prepare(fg, opacity);
      const pixel::SolidBlend565 solid(fg, opacity);
      for (unsigned bg = 0; bg <= 65535; ++bg) {
        const auto exact = pixel::blend(fg, bg, opacity);
        assert(table.apply(bg) == (GEA_PIXEL_FAST_BLEND ? solid.apply(bg) : exact));
        const int a = pixel::toRgb565(solid.apply(bg)), b = pixel::toRgb565(exact);
        assert(std::abs((a >> 11) - (b >> 11)) <= 1 && std::abs((a >> 5 & 63) - (b >> 5 & 63)) <= 1 &&
               std::abs((a & 31) - (b & 31)) <= 1);
      }
    }
  }
  // A translucent circle has rows on both sides of the length that switches to
  // the table. Its inside is one colour, the nearest one to the exact blend.
  for (int opacity : {89, 128, 213}) {
    constexpr int side = 80;
    const auto back = pixel::toNative(pixel::fromRgb565(0x08A4)), front = pixel::toNative(pixel::fromRgb565(0x1926));
    std::vector<pixel::native_t> picture(side * side, back);
    Canvas canvas;
    canvas.bindPixels(picture.data(), side, side);
    canvas.setGlobalAlpha(static_cast<std::uint8_t>(opacity));
    for (int y = 0; y < side; ++y) canvas.blendCoverageSpan(y, 0, y + 1, y % 2 ? 255 : 254, front);
    for (int y = 0; y < side; ++y)
      for (int x = 0; x <= y; ++x) assert(picture[y * side + x] == picture[side + (y % 2 ? 0 : -side)]);
    assert(picture[side] == pixel::blend(front, back, opacity));
  }
  constexpr int width = 43, height = 47;
  std::array<pixel::native_t, width * height> actual{}, reference{};
  Canvas fast, general;
  fast.bindPixels(actual.data(), width, height);
  general.bindPixels(reference.data(), width, height);
  uint32_t random = 42;
  auto next = [&] { random = random * 1664525 + 1013904223; return random; };
  for (unsigned sample = 0; sample < 256; ++sample) {
    const int sw = 1 + next() % 17, sh = 1 + next() % 17;
    const int dw = sw + 1 + next() % 30, dh = sh + 1 + next() % 30;
    const int dx = int(next() % 13) - 6, dy = int(next() % 13) - 6;
    std::vector<pixel::native_t> input(sw * sh);
    std::vector<uint8_t> alpha(input.size(), 255);
    for (auto& p : input) p = pixel::fromRgb565(next());
    for (const uint8_t opacity : {0, 77, 255}) {
      actual.fill(pixel::nativeColor(12, 34, 56));
      reference = actual;
      fast.setGlobalAlpha(opacity);
      general.setGlobalAlpha(opacity);
      fast.pushClip(2, 3, width - 5, height - 7);
      general.pushClip(2, 3, width - 5, height - 7);
      fast.drawImage(input.data(), nullptr, sw, sh, dx, dy, dw, dh);
      // An explicit opaque alpha plane forces the established general filter.
      general.drawImage(input.data(), alpha.data(), sw, sh, dx, dy, dw, dh);
      fast.popClip();
      general.popClip();
      for (size_t i = 0; i < actual.size(); ++i) {
        if (actual[i] != reference[i]) {
          std::fprintf(stderr, "Opaque scale differs: sample=%u pixel=%zu alpha=%u actual=%04x expected=%04x\n",
                       sample, i, opacity, unsigned(actual[i]), unsigned(reference[i]));
          return 1;
        }
      }
    }
  }
  // Masked minification. Cover unaligned source starts, mask tails,
  // full opaque rows and isolated partially transparent samples.
  fast.setGlobalAlpha(255);
  for (int sw = 45; sw <= 83; ++sw) {
    constexpr int sh = 57;
    std::vector<pixel::native_t> input(sw * sh);
    std::vector<uint8_t> alpha(input.size(), 255);
    for (auto& p : input) p = pixel::fromRgb565(next());
    for (int y = 0; y < sh; y += 2) {
      alpha[y * sw + next() % sw] = y % 4 ? 0 : 79;
      alpha[y * sw + sw - 2] = 123;
    }
    const auto base = pixel::nativeColor(12, 34, 56);
    actual.fill(base);
    fast.pushClip(1, 0, width - 2, height);
    fast.drawImage(input.data(), alpha.data(), sw, sh, 0, 0, width, height);
    fast.popClip();
    for (int y = 0; y < height; ++y) {
      for (int x = 1; x < width - 1; ++x) {
        const int i = (2 * y + 1) * sh / (2 * height) * sw + (2 * x + 1) * sw / (2 * width);
        const auto expected = alpha[i] == 255 ? input[i] : alpha[i] == 0 ? base
            : pixel::blendNative(input[i], base, alpha[i]);
        assert(actual[y * width + x] == expected);
      }
    }
  }
  std::puts("Opaque bilinear scaling matches general filtering across dimensions, clipping and opacity");
}
