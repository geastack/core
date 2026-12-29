// ctx.drawRows: a painter that fills the canvas strip by strip, sent either
// straight from the strips a display presents or through the canvas's pixels.
#include "canvas.h"
#include "display.h"
#include "display_present.h"
#include "native_test_harness.h"
#include "pixel.h"
#include "ui/canvas_element.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/tree_internal.h"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

namespace gea::framework::app::generated {
void drainMicrotasks() {}
} // namespace gea::framework::app::generated

namespace gea::framework::graphics::generated {
void ensureLinked() {}
} // namespace gea::framework::graphics::generated

namespace {
namespace pixel = gea::framework::graphics::pixel;
namespace present = gea::framework::display_present;
using namespace gea::embedded::ui;
using namespace gea::embedded::test;
using namespace gea::platform::display;

constexpr int kSide = 64;

// Different in every pixel's neighbourhood and in both of its bytes.
std::uint16_t shade(int x, int y) { return static_cast<std::uint16_t>(x * 1021 + y * 4099 + 0x1234); }

#define CHECK(condition)                                                                             \
  do {                                                                                               \
    if (!(condition)) {                                                                              \
      std::fprintf(stderr, "format %d line %d: %s\n", GEA_EMBEDDED_PIXEL_FORMAT, __LINE__, #condition); \
      std::abort();                                                                                  \
    }                                                                                                \
  } while (0)

DisplayRowPainter painter(int &nextRow, int width) {
  return [&nextRow, width](std::uint16_t *pixels, int columns, int y, int rows) {
    CHECK(columns == width);
    CHECK(y == nextRow && rows > 0);
    nextRow = y + rows;
    for (int row = 0; row < rows; ++row)
      for (int x = 0; x < columns; ++x) pixels[row * columns + x] = shade(x, y + row);
  };
}

void checkPanelOrder() {
#if GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
  for (int start = 0; start < 9; ++start) {
    for (int count : {0, 1, 7, 16, 31, 100}) {
      std::vector<std::uint16_t> row(120);
      for (int x = 0; x < 120; ++x) row[x] = shade(x, start);
      pixel::rgb565ToPanelOrder(row.data() + start, count);
      for (int x = 0; x < 120; ++x) {
        const bool inside = x >= start && x < start + count;
        CHECK(row[x] == (inside ? pixel::standard565ToNative(shade(x, start)) : shade(x, start)));
      }
    }
  }
#endif
}

#if !GEA_PIXEL_STORAGE_PACKED
DisplayPresentCommand painted(const std::shared_ptr<const DisplayRowPaint> &shared, int width, int height) {
  DisplayPresentCommand command{};
  command.type = DisplayPresentCommandType::PaintRows;
  command.paintRows = {&shared, width, height};
  return command;
}

// An app that names the rows it changed has only those sent, and what is drawn
// over them where it differs. Without a frame of its own before, all of them.
void checkChangedRows(const present::Frame &before, const DisplayRowPainter &paint) {
  const auto dirty = [&](DisplayRowPaint rows, const present::Frame *last, int height = kSide) {
    const auto shared = std::make_shared<const DisplayRowPaint>(std::move(rows));
    DisplayPresentCommand commands[2] = {painted(shared, kSide, height), {}};
    commands[1].type = DisplayPresentCommandType::FillRectRgb565;
    commands[1].fillRectRgb565 = {10, 20, 5, 6, pixel::nativeColor(255, 0, 0), 255, nullptr, 0};
    present::Frame frame;
    CHECK(present::extractFrame(commands, 2, frame));
    CHECK(present::namesChangedRows(frame.commands.front()) == (frame.commands.front().painter->changedCount >= 0));
    std::vector<present::Rect> regions(8);
    regions.resize(present::dirtyRects(last, frame, regions.data(), 8, kSide, kSide));
    return regions;
  };
  const auto two = dirty({paint, {4, 10, 40, 1000}, 2}, &before);
  CHECK(two.size() == 2);
  CHECK(two[0].x0 == 0 && two[0].y0 <= 4 && two[0].y0 >= 2 && two[0].x1 == kSide - 1 && two[0].y1 >= 9 && two[0].y1 <= 11);
  CHECK(two[1].x0 == 0 && two[1].y0 <= 40 && two[1].y0 >= 38 && two[1].x1 == kSide - 1 && two[1].y1 == kSide - 1);
  CHECK(dirty({paint, {}, 0}, &before).empty());
  CHECK(dirty({paint, {9, 9, -5, 0}, 2}, &before).empty());
  const auto all = dirty({paint, {4, 10}, 1}, nullptr);
  CHECK(all.size() == 1 && all[0].y0 == 0 && all[0].y1 == kSide - 1);
}

void checkStrips() {
  int next = 0;
  const auto shared = std::make_shared<const DisplayRowPaint>(DisplayRowPaint{painter(next, kSide)});
  const auto mark = pixel::nativeColor(255, 0, 0);
  DisplayPresentCommand commands[2] = {painted(shared, kSide, kSide), {}};
  commands[1].type = DisplayPresentCommandType::FillRectRgb565;
  commands[1].fillRectRgb565 = {10, 20, 5, 6, mark, 255, nullptr, 0};

  present::Frame frame, before;
  CHECK(present::extractFrame(commands, 2, frame));
  CHECK(present::extractFrame(commands, 2, before));
  CHECK(present::frameHasOpaqueBase(frame, kSide, kSide));
  CHECK(!present::frameHasOpaqueBase(frame, kSide + 1, kSide));
  present::Rect regions[8]{};
  // The same painter may paint something else: every present is a full one.
  CHECK(present::dirtyRects(&before, frame, regions, 8, kSide, kSide) == 1);
  CHECK(regions[0].x0 == 0 && regions[0].y0 == 0 && regions[0].x1 == kSide - 1 && regions[0].y1 == kSide - 1);

  checkChangedRows(before, shared->paint);

  const auto expected = [&](int x, int y) {
    return x >= 10 && x < 15 && y >= 20 && y < 26 ? mark : pixel::standard565ToNative(shade(x, y));
  };

  // As a display sends it, twice over: a screenshot replays the last frame.
  for (int round = 0; round < 2; ++round) {
    next = 0;
    for (int y = 0; y < kSide;) {
      const int rows = std::min(y ? 24 : 16, kSide - y);
      std::vector<pixel::native_t> strip(kSide * rows);
      present::rasterFrameRows(strip.data(), 0, kSide, y, rows, kSide, frame);
      for (int row = 0; row < rows; ++row)
        for (int x = 0; x < kSide; ++x) CHECK(strip[row * kSide + x] == expected(x, y + row));
      y += rows;
    }
    CHECK(next == kSide);
  }

  // A narrower region, and rows further apart than the picture is wide.
  next = 7;
  std::vector<pixel::native_t> window(21 * 30, 0);
  present::rasterFrameRowsStrided(window.data(), 30, 5, 13, 7, 21, kSide, frame);
  for (int row = 0; row < 21; ++row)
    for (int x = 0; x < 30; ++x) CHECK(window[row * 30 + x] == (x < 13 ? expected(5 + x, 7 + row) : 0));

  // Below the painter's area nothing is asked for and nothing is written.
  DisplayPresentCommand shorter = painted(shared, kSide, 10);
  present::Frame small;
  CHECK(present::extractFrame(&shorter, 1, small));
  next = 8;
  std::vector<pixel::native_t> tail(kSide * 8, 0);
  present::rasterFrameRows(tail.data(), 0, kSide, 8, 8, kSide, small);
  CHECK(next == 10);
  for (int row = 0; row < 8; ++row)
    for (int x = 0; x < kSide; ++x) CHECK(tail[row * kSide + x] == (row < 2 ? pixel::standard565ToNative(shade(x, 8 + row)) : 0));

  const std::shared_ptr<const DisplayRowPaint> none;
  DisplayPresentCommand empty = painted(none, kSide, kSide);
  CHECK(!present::extractFrame(&empty, 1, small));
}
#endif

void checkCanvas(bool batched) {
  resetNativeHost();
  setNativeDisplaySize(kSide, kSide);
  setViewportMetrics(kSide, kSide, 1);
  auto &document = Document::instance();
  auto root = document.createView();
  auto node = document.createCanvas();
  node.style().width(kSide);
  node.style().height(kSide);
  root.appendChild(node);
  document.mount(root, kSide, kSide);
  CanvasRenderingContext2D context(node.id());
  const auto mark = pixel::nativeColor(255, 255, 255);
  const auto alive = std::make_shared<int>(0);
  int next = 0;

  if (batched) context.beginBatch();
  // Covered by the rows, whatever came first.
  context.setFillStyle("#ffffff");
  context.fillRect(0, 0, kSide, kSide);
  context.drawRows([alive, paint = painter(next, kSide)](std::uint16_t *pixels, int width, int y, int rows) {
    paint(pixels, width, y, rows);
  });
  context.fillRect(3, 4, 5, 6);
  if (batched) context.endBatch();
  document.refreshMountedIfDirty();
  CHECK(next == kSide);
  CHECK(alive.use_count() == 1);
  for (int y = 0; y < kSide; ++y)
    for (int x = 0; x < kSide; ++x)
      CHECK(displayPixelAt(x, y) == (x >= 3 && x < 8 && y >= 4 && y < 10 ? mark : pixel::standard565ToNative(shade(x, y))));
}
} // namespace

int main() {
  checkPanelOrder();
#if !GEA_PIXEL_STORAGE_PACKED
  checkStrips();
#endif
  checkCanvas(true);
  checkCanvas(false);
  std::printf("canvas draw rows: ok (format %d)\n", GEA_EMBEDDED_PIXEL_FORMAT);
}
