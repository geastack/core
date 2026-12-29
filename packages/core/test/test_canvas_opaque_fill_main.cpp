#include "canvas.h"
#include "pixel.h"
#include "display.h"
#include "display_present.h"
#include "native_test_harness.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/tree_internal.h"

#include <cassert>
#include <cstdio>
#include <vector>

namespace gea::framework::app::generated {
void drainMicrotasks() {}
} // namespace gea::framework::app::generated

namespace gea::framework::graphics::generated {
void ensureLinked() {}
} // namespace gea::framework::graphics::generated

namespace {
namespace pixel = gea::framework::graphics::pixel;
using namespace gea::embedded::ui;
using namespace gea::embedded::test;

// A pair is two consecutive ImageData565 words, including when written
// through a Uint32Array. Swapping the entire 32-bit value reverses them.
static_assert(pixel::standard565(pixel::native565(0xf81f)) == 0xf81f);
static_assert(pixel::standard565Pair(pixel::native565Pair(0x07e0f800u)) == 0x07e0f800);
#if GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565 && GEA_EMBEDDED_PIXEL_PANEL_ENDIAN
static_assert(pixel::native565(0x0843) == 0x4308);
static_assert(static_cast<std::uint32_t>(pixel::native565Pair(0x07e0f800u)) == 0xe00700f8u);
#else
static_assert(pixel::native565(0x0843) == 0x0843);
static_assert(pixel::native565Pair(0x07e0f800u) == 0x07e0f800);
#endif

void checkRect(int x, int y, int width, int height, pixel::native_t expected) {
  for (int row = y; row < y + height; ++row) {
    for (int column = x; column < x + width; ++column) {
      const auto actual = displayPixelAt(column, row);
      if (actual != expected) {
        std::fprintf(stderr, "format %d: (%d,%d) got 0x%08x, expected 0x%08x\n",
                     GEA_EMBEDDED_PIXEL_FORMAT, column, row,
                     static_cast<unsigned>(actual), static_cast<unsigned>(expected));
        std::abort();
      }
    }
  }
}

void checkGradients() {
  auto &list = DisplayList::instance();
  for (const int fill : {1, 2}) {
    // Repeatedly replay the same box to warm its cache, then change only blue.
    for (const auto color : {pixel::nativeColor(0, 0, 0), pixel::nativeColor(0, 0, 255)}) {
      for (int repeat = 0; repeat < 3; ++repeat) {
        list.clear();
        Node node{};
        node.type = NodeType::View;
        node.layout.x = 8;
        node.layout.y = 8;
        node.layout.width = 48;
        node.layout.height = 48;
        node.style.has_bg = 1;
        node.style.bg_alpha = 255;
        node.style.bg_fill = fill;
        auto &style = rstyleMut(node.style);
        style.bg_gradient_from_color = color;
        style.bg_gradient_to_color = color;
        style.bg_gradient_from_alpha = 255;
        style.bg_gradient_to_alpha = 255;
        style.bg_gradient_angle = 900;
        style.bg_radial_gradient = fill == 2;
        style.bg_radial_gradient_from_color = color;
        style.bg_radial_gradient_to_color = color;
        style.bg_radial_gradient_from_alpha = 255;
        style.bg_radial_gradient_to_alpha = 255;
        style.bg_radial_gradient_cx = 500;
        style.bg_radial_gradient_cy = 500;
        style.bg_radial_gradient_rx = 500;
        style.bg_radial_gradient_ry = 500;
        style.bg_radial_gradient_stop = 1000;
        ViewRenderer::recordBox(node);
        list.replay();
        checkRect(8, 8, 48, 48, color);
      }
    }
  }
  list.clear();
}

void checkPressAndRecolor() {
  auto &document = Document::instance();
  auto &tree = Tree::instance();
  const auto root = document.createView();
  const auto button = document.createButton();
  button.style().width(48);
  button.style().height(32);
  button.style().setProperty("border-radius", "0");
  button.style().setProperty("background-color", "#123456");
  root.appendChild(button);
  document.mount(root, 64, 64);
  const auto normal = pixel::nativeColor(0x12, 0x34, 0x56);
  const auto &layout = tree.node(button.id()).layout;
  checkRect(layout.x, layout.y, 48, 32, normal);
  tree.pointerDown(layout.x + 8, layout.y + 8);
  document.refreshMountedIfDirty();
  const auto pressed = tree.node(button.id()).computedStyle().bg_color;
  // GRAY2 and GRAY1 have 4 and 2 levels: the slightly darker pressed shade
  // of #123456 lands on the same level there, which is right.
  if (GEA_PIXEL_STORAGE_PACKED_BITS == 0 || GEA_PIXEL_STORAGE_PACKED_BITS == 4)
    assert(pressed != normal);
  checkRect(layout.x, layout.y, 48, 32, pressed);
  tree.pointerUp();
  document.refreshMountedIfDirty();
  checkRect(layout.x, layout.y, 48, 32, normal);
  button.style().setProperty("background-color", "#1234EF");
  document.refreshMountedIfDirty();
  checkRect(layout.x, layout.y, 48, 32, pixel::nativeColor(0x12, 0x34, 0xEF));
}
}

int main() {
  using gea::framework::graphics::Canvas;
  namespace pixel = gea::framework::graphics::pixel;
  const auto base = pixel::nativeFromRrggbbaa(0x123456ff);
  const auto color = pixel::nativeFromRrggbbaa(0xc19bffff);
  {
    namespace present = gea::framework::display_present;
    using namespace gea::platform::display;
    DisplayPresentCommand commands[2]{};
    commands[0].type = DisplayPresentCommandType::Clear;
    commands[0].clear.color = base;
    commands[1].type = DisplayPresentCommandType::DrawImageScaled;
    auto &scale = commands[1].drawImageScaled;
    std::vector<pixel::native_t> grid(32 * 32, base);
    scale.pixels = grid.data();
    scale.srcWidth = scale.srcHeight = 32;
    scale.w = scale.h = 256;
    scale.tintColor = base;
    scale.alpha = 255;
    scale.bilinearBlocks = true;
    present::Frame before, after;
    grid[3 * 32 + 3] = color;
    assert(present::extractFrame(commands, 2, before));
    grid[3 * 32 + 3] = base;
    grid[30 * 32 + 30] = color;
    assert(present::extractFrame(commands, 2, after));
    present::Rect regions[8]{};
    int count = 0;
    for (const auto *frame : {&before, &after})
      present::addCommandBounds(frame->commands[1], regions, &count, 8, 256, 256);
    const auto covered = [&](int v) {
      for (int i = 0; i < count; ++i)
        if (regions[i].x0 <= v && v <= regions[i].x1 && regions[i].y0 <= v && v <= regions[i].y1) return true;
      return false;
    };
    assert(covered(24) && covered(35) && covered(240) && !covered(128));
  }
  // Odd widths and strides put row ends inside a packed byte on every packed
  // depth (2, 4 and 8 px/byte), so partial leading and trailing bytes are hit.
  for (const int stride : {19, 24, 29}) {
    for (const bool scrolling : {false, true}) {
#if GEA_PIXEL_STORAGE_PACKED
      // Packed formats store the panel's own sub-byte rows: read them back
      // through the same packing the canvas writes.
      const int rowBytes = pixel::packed::rowBytes(stride);
      std::vector<std::uint8_t> storage(static_cast<std::size_t>(rowBytes) * 11);
      for (int row = 0; row < 11; ++row)
        pixel::packed::fillSpan(storage.data() + row * rowBytes, 0, stride, base);
      auto *bound = reinterpret_cast<pixel::native_t *>(storage.data());
      const auto at = [&](int physical, int column) {
        return static_cast<pixel::native_t>(pixel::packed::get(storage.data() + physical * rowBytes, column));
      };
#else
      std::vector<pixel::native_t> storage(stride * 11, base);
      auto *bound = storage.data();
      const auto at = [&](int physical, int column) { return storage[physical * stride + column]; };
#endif
      Canvas canvas;
      canvas.bindPixels(bound, 19, 11, stride);
      if (scrolling)
        canvas.setScrollRegion(2, 7, 3);
#if GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
      // Check the fused filter against independent vertical and horizontal
      // interpolation. Include a clip cutting both axes inside a 2x2 block.
      const pixel::native_t grid[] = {color, base, 0xffff, base, 0, color};
      const auto spread = [](pixel::native_t c) {
        const auto v = unsigned(pixel::standard565(c));
        return int((v | (v << 16)) & 0x07e0f81f);
      };
      const auto blend = [](int a, int b, int weight) {
        return (a + (((b - a) * weight) >> 3)) & 0x07e0f81f;
      };
      for (int inset : {0, 1, 3}) {
        canvas.clear(base);
        canvas.setImageTint(base, 0);
        canvas.pushClip(inset, inset, 19 - inset * 2, 11 - inset * 2);
        canvas.drawImage(grid, nullptr, 3, 2, 0, 0, 24, 16, true, true);
        canvas.popClip();
        for (int y = 0; y < 11; ++y) {
          int band[3];
          const int cy = y / 8, fy = (y / 2) % 4;
          const int adj = fy < 2 ? 0 : 1;
          for (int i = 0; i < 3; ++i)
            band[i] = blend(spread(grid[cy * 3 + i]), spread(grid[adj * 3 + i]), fy == 0 || fy == 3 ? 3 : 1);
          for (int x = 0; x < stride; ++x) {
            auto expected = base;
            if (x >= inset && x < 19 - inset && y >= inset && y < 11 - inset) {
              const int cx = x / 8, fx = (x / 2) % 4;
              const int other = fx < 2 ? std::max(0, cx - 1) : std::min(2, cx + 1);
              const int v = blend(band[cx], band[other], fx == 0 || fx == 3 ? 3 : 1);
              expected = pixel::native565((v | (v >> 16)) & 0xffff);
            }
            assert(at(canvas.rowToPhysical(y), x) == expected);
          }
        }
      }
      canvas.clear(base);
#endif
      canvas.pushClip(0, 2, 19, 4);
      canvas.fillRect(-5, -5, 30, 30, color);
      for (int row = 0; row < 11; ++row) {
        const int physical = canvas.rowToPhysical(row);
        for (int column = 0; column < stride; ++column) {
          assert(at(physical, column) ==
                 (row >= 2 && row <= 5 && column < 19 ? color : base));
        }
      }
      canvas.popClip();
      canvas.clear(base);
      for (int physical = 0; physical < 11; ++physical)
        for (int column = 0; column < stride; ++column)
          assert(at(physical, column) == base);
      // Both axes start on the second half of a doubled sample. A screen
      // strip must keep the original sampling phase, including odd widths.
      const pixel::native_t tile[] = {color, base, color, base, color, base};
      canvas.pushClip(2, 2, 4, 3);
      canvas.drawImage(tile, nullptr, 3, 2, 1, 1, 6, 4, true);
      canvas.popClip();
      for (int y = 0; y < 11; ++y) {
        for (int x = 0; x < stride; ++x) {
          const auto expected = x >= 2 && x < 6 && y >= 2 && y < 5
              ? tile[((y - 1) / 2) * 3 + (x - 1) / 2] : base;
          assert(at(canvas.rowToPhysical(y), x) == expected);
        }
      }
      // One full row pair, an odd final column, and a single trailing row.
      canvas.clear(base);
      canvas.pushClip(1, 1, 5, 3);
      canvas.drawImage(tile, nullptr, 3, 2, 1, 1, 6, 4, true);
      canvas.popClip();
      for (int y = 0; y < 11; ++y) {
        for (int x = 0; x < stride; ++x) {
          const auto expected = x >= 1 && x < 6 && y >= 1 && y < 4
              ? tile[((y - 1) / 2) * 3 + (x - 1) / 2] : base;
          assert(at(canvas.rowToPhysical(y), x) == expected);
        }
      }
      canvas.clear(base);
      canvas.setGlobalAlpha(127);
      canvas.fillRect(0, 0, 19, 11, color);
      const auto blended = pixel::blendNative(color, base, 127);
      assert(at(canvas.rowToPhysical(5), 5) == blended);
      if (stride > 19)
        assert(at(5, 19) == base);
      canvas.fillRectOpaque(0, 0, 19, 11, color);
      assert(at(canvas.rowToPhysical(5), 5) == color);
      if (stride > 19)
        assert(at(5, 19) == base);
    }
  }
  resetNativeHost();
  setNativeDisplaySize(64, 64);
  checkGradients();
  checkPressAndRecolor();
  std::printf("PASS: native color pixel checks in format %d\n", GEA_EMBEDDED_PIXEL_FORMAT);
  std::puts(
      "PASS: contiguous opaque fills preserve clipping, stride padding, scroll mapping and alpha");
}
