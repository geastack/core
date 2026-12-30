#include "display.h"
#include "canvas.h"
#include "display_present.h"
#include "host/image.h"
#include "image.h"
#include "fixtures/rom-png/miniz.h"
#include "native_test_harness.h"
#include "platform/file_cache.h"
#include "ui/canvas_element.h"
#include "ui/document.h"
#include "ui/image.h"
#include <fstream>
#include <iterator>
#include "ui/internal.h"
#include "ui/tree_internal.h"
#include "ui/tree_state.h"

#include <array>
#include <algorithm>
#include <ctime>
#include <cstdlib>
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

// This fixture mounts runtime files and has no build-embedded asset table.
// Production builds provide this function through generated assets. On
// Windows (COFF) a weak definition collides with the weak reference
// host/image.cpp makes ("duplicate symbol"); nothing else defines it in this
// program, so there it is an ordinary definition.
#if defined(_WIN32)
extern "C" bool
#else
extern "C" __attribute__((weak)) bool
#endif
gea_embedded_asset_lookup(const char *, const unsigned char **, unsigned long *) {
  return false;
}

namespace gea::framework::app::generated {
void drainMicrotasks() {}
} // namespace gea::framework::app::generated

namespace gea::framework::graphics::generated {
void __attribute__((weak)) ensureLinked() {}
} // namespace gea::framework::graphics::generated

using namespace gea::embedded::ui;
using namespace gea::embedded::test;
namespace graphics = gea::framework::graphics;
namespace pixel = graphics::pixel;

static void compareLayouts(graphics::ImageSource pages) {
  constexpr int w = 319, h = 293;
  std::vector<pixel::native_t> rgb(w * h), a(410 * 502), b(a.size());
  std::vector<uint8_t> alpha(w * h);
  for (int y = 0; y < h; ++y) {
    auto row = pages.row(y, w);
    std::copy_n(row.pixels, w, rgb.data() + y * w);
    if (row.alpha) std::copy_n(row.alpha, w, alpha.data() + y * w);
  }
  graphics::ImageSource flat{rgb.data(), pages.hasAlpha() ? alpha.data() : nullptr, nullptr};
  graphics::Canvas canvas;
  auto check = [&](const char *name, auto draw) {
    std::fill(a.begin(), a.end(), 0);
    std::fill(b.begin(), b.end(), 0);
    canvas.bindPixels(a.data(), 410, 502);
    draw(flat);
    canvas.bindPixels(b.data(), 410, 502);
    draw(pages);
    assert(a == b && std::any_of(a.begin(), a.end(), [](auto v) { return v != 0; }));
    if (!std::getenv("GEA_IMAGE_BENCH")) return;
    auto time = [&](graphics::ImageSource src) {
      auto now = []() -> double {
#ifdef CLOCK_THREAD_CPUTIME_ID
        timespec t{};
        if (!clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
#endif
        return std::clock() * 1e6 / CLOCKS_PER_SEC;
      };
      double start = now();
      for (int i = 0; i < 30; ++i) draw(src);
      return (now() - start) / 30;
    };
    double direct[9], indexed[9];
    for (int i = 0; i < 9; ++i) {
      if (i % 2) indexed[i] = time(pages);
      direct[i] = time(flat);
      if (!(i % 2)) indexed[i] = time(pages);
    }
    std::sort(direct, direct + 9);
    std::sort(indexed, indexed + 9);
    std::printf("%s %s flat %.2f us paged %.2f us\n", pages.hasAlpha() ? "RGBA" : "RGB", name, direct[4], indexed[4]);
  };
  check("copy", [&](auto s) { canvas.drawImage(s, w, h, 0, 0); });
  check("down", [&](auto s) { canvas.drawImage(s, w, h, 0, 0, 162, 143); });
  check("up", [&](auto s) { canvas.drawImage(s, w, h, 0, 0, 410, 502); });
  check("rounded", [&](auto s) { canvas.drawImageRounded(s, w, h, 0, 0, 150, 170, 2, 8, 24, 15); });
  check("rotate", [&](auto s) { canvas.drawImageRotated90CW(s, w, h, 0, 0, h, w); });
  if (!pages.hasAlpha()) {
    std::fill(a.begin(), a.end(), 0);
    canvas.bindPixels(a.data(), 410, 502);
    canvas.drawImageRotated90CW(pages, w, h, -17, -11, 277, 318);
    for (int y = 0; y < 307; ++y)
      for (int x = 0; x < 260; ++x) {
        const int sx = ((y + 11) * 2 + 1) * w / (2 * 318);
        const int sy = h - 1 - ((x + 17) * 2 + 1) * h / (2 * 277);
        assert(a[y * 410 + x] == rgb[sy * w + sx]);
      }
  }
  check("tile", [&](auto s) { canvas.drawImageTiledX(s, w, h, -20, 0, 430); });
  check("double", [&](auto s) { canvas.drawImage(s, w, h, -100, -72, 2*w, 2*h, true); });
  check("blocks", [&](auto s) { canvas.drawImage(s, w, h, -20, -40, 8*w, 8*h, false, true); });
}

static bool mounted() { return true; }

static int liveImages() {
  int live = 0;
  for (int id = 0; id < graphics::kImageMax; ++id)
    live += graphics::ImageStore::instance().width(id) > 0;
  return live;
}

static void writeGrayImage(const std::string &path, unsigned char gray) {
  std::vector<std::uint8_t> bytes{'G', 'T', 'H', 'M', 8, 0, 8, 0};
  bytes.resize(8 + 64, gray);
  assert(gea::host::image.writeFile(path, bytes));
}

static void assertGray(int x, int y, unsigned char gray) {
  if (displayPixelAt(x, y) != pixel::fromRgb888(gray, gray, gray))
    std::fprintf(stderr,
                 "FAIL pixel (%d,%d): actual=%x expected=%x gray=%u live=%d\n",
                 x, y, static_cast<unsigned>(displayPixelAt(x, y)),
                 static_cast<unsigned>(pixel::fromRgb888(gray, gray, gray)),
                 gray, liveImages());
  assert(displayPixelAt(x, y) == pixel::fromRgb888(gray, gray, gray));
}

static void assertSnapshotGray(int x, int y, unsigned char gray) {
  std::array<std::uint16_t, 32 * 32> snapshot{};
  assert(renderRetainedSnapshotRgb565(snapshot.data(), 32, 32));
  assert(snapshot[y * 32 + x] ==
         pixel::toRgb565(pixel::fromRgb888(gray, gray, gray)));
  // The null host does not implement snapshot canvas rebind restoration.
  // Restore its display binding before any later frame uses the stack buffer.
  setNativeDisplaySize(32, 32);
  DisplayList::instance().replay();
  gea::platform::display::Display::flush();
}

int main(int argc, char **argv) {
  assert(argc == 3);
  const std::string firstPath =
      std::string(argv[1]) + "/image-lifetime-first.gthm";
  const std::string secondPath =
      std::string(argv[1]) + "/image-lifetime-second.gthm";
  gea::platform::storage::setMountProvider(mounted);
  writeGrayImage(firstPath, 48);
  writeGrayImage(secondPath, 208);
  resetNativeHost();
  setNativeDisplaySize(32, 32);
  setViewportMetrics(32, 32, 1);
  auto &document = Document::instance();
  auto &images = graphics::ImageStore::instance();
  {
    using namespace gea::framework::display_present;
    Command a, b;
    a.type = b.type = gea::platform::display::DisplayPresentCommandType::DrawImageScaled;
    std::array<pixel::native_t, 81> pixels{};
    a.pixels = b.pixels = pixels.data();
    a.srcWidth = b.srcWidth = a.srcHeight = b.srcHeight = 9;
    a.w = b.w = a.h = b.h = 9;
    assert(commandsEqual(a, b));
    b.radius = 4;
    assert(!commandsEqual(a, b));

    // Switching between image and batch commands must preserve both inline
    // and separately allocated entries when the frame changes owners.
    constexpr int n = kInlineCircleEntryCapacity + 1;
    std::array<std::uint16_t, n> coords{};
    std::array<pixel::native_t, n> colors{};
    gea::platform::display::DisplayPresentCommand batch{};
    batch.type = gea::platform::display::DisplayPresentCommandType::FillCirclesRgb565;
    for (int count : {1, n - 1, n}) {
      coords[count - 1] = count;
      batch.fillCirclesRgb565 = {coords.data(), coords.data(), colors.data(), count, 3, 255};
      Frame frame;
      assert(extractFrame(&batch, 1, frame, true));
      Command moved = std::move(frame.commands.front());
      frame.clear();
      assert(moved.circleEntries()[count - 1].x == count);
    }
  }
  {
    auto canvas = document.createCanvas();
    canvas.style().width(32);
    canvas.style().height(32);
    document.mount(canvas, 32, 32);
    auto context = CanvasElement(canvas.id()).getContext2D();
    // Two public handles can wrap the same storage. A scaled batch must pin
    // the handle passed to drawImage, even if a lower slot has identical pixels.
    std::array<pixel::native_t, 16> sharedPixels{};
    for (bool circular : {false, true}) {
      const int first = images.registerBuffer(sharedPixels.data(), 4, 4);
      const int second = images.registerBuffer(sharedPixels.data(), 4, 4);
      assert(first >= 0 && second > first);
      assert(images.idForPixels(sharedPixels.data(), second) == second);
      assert(images.idForPixels(sharedPixels.data(), first) == first);
      assert(images.idForPixels(sharedPixels.data(), -1) == first);
      assert(images.idForPixels(sharedPixels.data(), graphics::kImageMax) == first);
      assert(images.idForPixels(sharedPixels.data() + 1, second) == -1);
      context.beginBatch();
      if (circular) context.drawImageCircle(second, 0, 0, 7, 7);
      else context.drawImage(second, 0, 0, 7, 7);
      images.dispose(first);
      images.dispose(second);
      assert(images.width(first) == 0 && images.width(second) == 4);
      context.endBatch();
      document.refresh(canvas, 32, 32);
    }
    canvas.remove();
  }
  auto root = document.createView();
  root.style().width(32);
  root.style().height(32);
  root.style().backgroundColor(pixel::fromRgb888(0, 0, 0));
  auto image = document.createImage();
  image.style().width(8);
  image.style().height(8);
  root.appendChild(image);
  document.mount(root, 32, 32);

  // Exceed the entire 96-slot pool twice. Both pictures must still render,
  // with only the current decode and any retired frame reader alive.
  for (int step = 0; step < 200; ++step) {
    const bool second = step % 2;
    const auto before = DisplayList::instance().recordSerial();
    // A repaint outside the image box would erase this untouched pixel.
    if (step > 0) gea::platform::display::Display::canvas()->pixels()[31 * 32 + 31] = 0xf800;
    image.setAttribute("src", second ? secondPath.c_str() : firstPath.c_str());
    if (step == 0) {
      assert(treeState().displayListDirty);
      assert(!treeState().displayListRebuildStructural);
    }
    else assert(!treeState().displayListDirty);
    document.refresh(root, 32, 32);
    if (step > 0) assert(DisplayList::instance().recordSerial() == before);
    if (step > 0) assert(displayPixelAt(31, 31) == 0xf800);
    assertGray(2, 2, second ? 208 : 48);
    assertSnapshotGray(2, 2, second ? 208 : 48);
    assert(liveImages() <= 2);
  }

  // A definite CSS length need not be stored in width/height directly.
  // Swapping the asset in this box must leave unrelated pixels untouched.
  image.style().setProperty("width", "calc(4px + 4px)");
  image.style().setProperty("height", "calc(4px + 4px)");
  document.refresh(root, 32, 32);
  gea::platform::display::Display::flush();
  const auto swappedSerial = DisplayList::instance().recordSerial();
  gea::platform::display::Display::canvas()->pixels()[31 * 32 + 31] = 0xf800;
  image.setAttribute("src", firstPath.c_str());
  assert(!treeState().displayListRebuildStructural);
  document.refresh(root, 32, 32);
  assert(Tree::instance().node(image.id()).layout.width == 8);
  assert(Tree::instance().node(image.id()).layout.height == 8);
  assert(DisplayList::instance().recordSerial() == swappedSerial);
  assert(displayPixelAt(31, 31) == 0xf800);
  assertGray(2, 2, 48);

  // An overwritten upload at the same pathname must not show a cached decode.
  writeGrayImage(secondPath, 112);
  image.setAttribute("src", secondPath.c_str());
  document.refresh(root, 32, 32);
  assertGray(2, 2, 112);
  image.classList().set("image-lifetime-recompute");
  document.refresh(root, 32, 32);
  assertGray(2, 2, 112);

  // A detached clone shares its decode, then remains valid after the original
  // changes and is destroyed. Retained replay must not read reclaimed pixels.
  auto clone = image.cloneNode(false);
  clone.style().setProperty("position", "absolute");
  clone.style().left(16);
  clone.style().top(0);
  root.appendChild(clone);
  image.setAttribute("src", firstPath.c_str());
  // The previous frame owns its original pixels until rerecording completes.
  assertSnapshotGray(2, 2, 112);
  document.refresh(root, 32, 32);
  assertGray(2, 2, 48);
  assertGray(18, 2, 112);
  image.remove();
  document.refresh(root, 32, 32);
  assertSnapshotGray(18, 2, 112);
  clone.remove();
  document.refresh(root, 32, 32);
  DisplayList::instance().clear();
  assert(liveImages() == 0);

  // Disposing a handle after enqueueing a canvas image must not invalidate
  // the batch's raw source pointer before endBatch consumes it.
  auto canvas = document.createCanvas();
  canvas.style().width(8);
  canvas.style().height(8);
  root.appendChild(canvas);
  document.refresh(root, 32, 32);
  auto context = CanvasElement(canvas.id()).getContext2D();
  const int canvasId = static_cast<int>(gea::host::image.loadFile(firstPath));
  assert(canvasId >= 0);
  gea::platform::display::DisplayPresentCommand exported{};
  exported.type = gea::platform::display::DisplayPresentCommandType::DrawImage;
  exported.drawImage = {images.currentPixels(canvasId),
                        images.currentAlpha(canvasId),
                        8,
                        8,
                        0,
                        0,
                        255};
  gea::framework::display_present::Frame extracted;
  assert(
      gea::framework::display_present::extractFrame(&exported, 1, extracted));
  context.beginBatch();
  context.drawImage(canvasId, 0, 0);
  images.dispose(canvasId);
  context.endBatch();
  document.refresh(root, 32, 32);
  assertGray(2, 2, 48);
  assertSnapshotGray(2, 2, 48);
  canvas.remove();
  document.refresh(root, 32, 32);
  DisplayList::instance().clear();
  assert(liveImages() == 1);
  std::array<pixel::native_t, 64> retiredFrame{};
  gea::framework::display_present::rasterFrameRows(retiredFrame.data(), 0, 8, 0,
                                                   8, 8, extracted);
  for (const auto color : retiredFrame)
    assert(color == pixel::fromRgb888(48, 48, 48));
  extracted.commands.clear();
  assert(liveImages() == 0);

  // Public handles keep their existing explicit-dispose contract, but an
  // already recorded frame must survive disposal until that reader retires.
  auto explicitImage = document.createImage();
  explicitImage.style().width(8);
  explicitImage.style().height(8);
  root.appendChild(explicitImage);
  const int explicitId = static_cast<int>(gea::host::image.loadFile(firstPath));
  assert(explicitId >= 0);
  ImageElement(explicitImage.id()).imageId(explicitId);
  document.refresh(root, 32, 32);
  images.dispose(explicitId);
  assertSnapshotGray(2, 2, 48);
  explicitImage.remove();
  document.refresh(root, 32, 32);
  DisplayList::instance().clear();
  assert(liveImages() == 0);

  // Real JPEG loading follows the same filesystem ownership path.
  auto jpeg = document.createImage();
  jpeg.style().width(8);
  jpeg.style().height(8);
  root.appendChild(jpeg);
  for (int step = 0; step < 100; ++step) {
    jpeg.setAttribute("src", argv[2]);
    document.refresh(root, 32, 32);
    assert(liveImages() <= 2);
  }
  jpeg.removeAttribute("src");
  document.refresh(root, 32, 32);
  DisplayList::instance().clear();
  assert(liveImages() == 0);
  jpeg.setAttribute("src", argv[2]);
  document.refresh(root, 32, 32);
  assert(liveImages() == 1);
  document.clear();
  DisplayList::instance().clear();
  assert(liveImages() == 0);
  // Reusing a frame for a shorter non-image frame, or an empty frame, must
  // release its previous image leases even when vector capacity is retained.
  for (int replacement = 0; replacement < 2; ++replacement) {
    const int id = static_cast<int>(gea::host::image.loadFile(firstPath));
    exported.drawImage.pixels = images.currentPixels(id);
    assert(
        gea::framework::display_present::extractFrame(&exported, 1, extracted));
    images.dispose(id);
    assert(liveImages() == 1);
    if (replacement == 0) {
      gea::platform::display::DisplayPresentCommand empty{};
      empty.type = gea::platform::display::DisplayPresentCommandType::Clear;
      empty.clear.color = 0;
      assert(
          gea::framework::display_present::extractFrame(&empty, 1, extracted));
    } else {
      assert(!gea::framework::display_present::extractFrame(nullptr, 0,
                                                            extracted));
    }
    assert(liveImages() == 0);
  }
  // A large deferred still drawn by a canvas every frame holds no reference.
  // The per-frame idle release must keep it decoded while it is drawn (a
  // re-decode per frame was 114 ms of nimbus's 148 ms frame on the Mosaico),
  // and still drop it once a frame goes by without a draw.
  {
    static std::vector<std::uint8_t> encoded;
    FILE *file = std::fopen(argv[2], "rb");
    assert(file);
    std::fseek(file, 0, SEEK_END);
    encoded.resize(static_cast<std::size_t>(std::ftell(file)));
    std::fseek(file, 0, SEEK_SET);
    assert(std::fread(encoded.data(), 1, encoded.size(), file) == encoded.size());
    std::fclose(file);
    const int id = images.decodeDeferred(encoded.data(), static_cast<int>(encoded.size()));
    assert(id >= 0);
    const pixel::native_t *drawn = images.currentPixels(id);
    assert(drawn);
    for (int frame = 0; frame < 3; ++frame) {
      images.releaseIdleDecodes();
      assert(images.idForPixels(drawn) == id);
      assert(images.currentPixels(id) == drawn);
    }
    images.releaseIdleDecodes();  // drawn during the last frame: kept
    assert(images.idForPixels(drawn) == id);
    images.releaseIdleDecodes();  // a frame without a draw: released
    assert(images.idForPixels(drawn) == -1);
    assert(images.currentPixels(id));  // the next draw decodes it again
    images.dispose(id);
  }
  auto fragmentedImage = [&](const std::vector<unsigned char> &data) {
    const int id = images.decodeDeferred(data.data(), int(data.size()));
    setNativeAllocationLimit(32768);
    const auto src = images.source(id);
    setNativeAllocationLimit(0);
    assert(src.rows && !src.pixels && images.source(id).rows == src.rows);
    return id;
  };
  // One retained command covers all pages, including the final short page.
  for (int channels : {3, 4}) {
    std::ifstream file(std::string(argv[1]) + "/pages-" + std::to_string(channels) + ".png", std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)), {});
    for (bool deferred : {false, true}) {
      const int flat = deferred ? images.decodeDeferred(data.data(), int(data.size()))
                                : images.decode(data.data(), int(data.size()));
      const auto src = images.source(flat);
      assert(src.pixels && !src.rows && src.hasAlpha() == (channels == 4));
      assert(src.row(292, 319).pixels[318] == pixel::fromRgb888(62, 36, 98));
      images.dispose(flat);
    }
    if (channels == 4) {
      beforePngInflate = [] { setNativeAllocationLimit(65536); };
      const int retry = images.decode(data.data(), int(data.size()));
      beforePngInflate = nullptr;
      setNativeAllocationLimit(0);
      const auto src = images.source(retry);
      assert(src.rows && src.row(0, 319).opacity(0) == 128 && src.row(150, 319).opacity(0) == 255);
      images.dispose(retry);
    }
    const int id = fragmentedImage(data);
    assert(id >= 0);
    auto parent = document.createView();
    auto photo = document.createImage();
    photo.style().setProperty("position", "absolute");
    photo.style().width(319);
    photo.style().height(293);
    parent.appendChild(photo);
    ImageElement(photo.id()).imageId(id);
    document.mount(parent, 32, 32);
    document.refresh(parent, 32, 32);
    auto &list = DisplayList::instance();
    int y = 0, blocks = 0;
    for (int i = 0; i < list.commandCount(); ++i) {
      auto *cmd = list.commandAt(i);
      if (cmd->type != DisplayCommandType::BlitImage) continue;
      const auto &b = cmd->blit;
      assert(b.dy == y && b.sourceWidth == 319 && b.sourceHeight > 0);
      assert(!b.pixels && b.rows && images.idForPixels(b.identity()) == id);
      assert(b.hasAlpha() == (channels == 4));
      for (; y < b.sourceHeight; ++y) {
        const auto row = b.row(y, 319);
        for (int x = 0; x < 319; ++x) {
          assert(row.pixels[x] == pixel::fromRgb888(x & 255, y & 255, (x + y) & 255));
          if (row.alpha) assert(row.alpha[x] == ((y >= 102 && y < 204) || (x + y) % 7 ? 255 : 128));
        }
      }
      ++blocks;
    }
    assert(y == 293 && blocks == 1);
    compareLayouts(images.source(id));
    const pixel::native_t *scaled = nullptr, *again = nullptr;
    const uint8_t *alpha = nullptr;
    assert(images.scaledPixels(id, 638, 586, &scaled, &alpha));
    assert(scaled && (alpha != nullptr) == (channels == 4));
    assert(scaled[638 * 586 - 1] == pixel::fromRgb888(62, 36, 98));
    assert(images.scaledPixels(id, 638, 586, &again, &alpha) && again == scaled);
    assert(images.source(id).rows);
    gea::platform::display::DisplayPresentCommand present{};
    present.type = gea::platform::display::DisplayPresentCommandType::DrawImage;
    present.drawImage = {nullptr, nullptr, 319, 293, 0, 0, 255};
    present.imageRows = images.source(id).rows;
    gea::platform::display::Display::clear();
    assert(gea::platform::display::Display::present(&present, 1));
    assert(displayPixelAt(8, 8) == pixel::fromRgb888(8, 8, 16));
    gea::framework::display_present::Frame pinned;
    assert(gea::framework::display_present::extractFrame(&present, 1, pinned, true));
    assert(pinned.commands.front().imageReference.id() == id);
    images.dispose(id);
    list.pruneImageReferences();
    list.replayDirectDirtyRegion(1, 1, 10, 10, -1);
    assert(displayPixelAt(8, 8) == pixel::fromRgb888(8, 8, 16));
    photo.remove();
    document.refresh(parent, 32, 32);
    list.clear();
    images.releaseIdleDecodes();
    std::array<pixel::native_t, 319> last{};
    gea::framework::display_present::rasterFrameRows(last.data(), 0, 319, 292, 1, 293, pinned);
    assert(last[318] == pixel::fromRgb888(62, 36, 98));
    pinned.clear();
    assert(liveImages() == 0);
  }
  // Every transform should use the same paged image without flattening it.
  for (int mode = 0; mode < 3; ++mode) {
    std::ifstream file(std::string(argv[1]) + "/pages-3.png", std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)), {});
    const int id = fragmentedImage(data);
    assert(id >= 0);
    auto parent = document.createView();
    auto photo = document.createImage();
    photo.style().setProperty("position", "absolute");
    photo.style().width(mode == 0 ? 20 : 319);
    photo.style().height(mode == 0 ? 20 : 293);
    if (mode == 1) photo.style().setProperty("border-radius", "8px");
    if (mode == 2) photo.style().setProperty("transform", "rotate(5deg)");
    parent.appendChild(photo);
    ImageElement(photo.id()).imageId(id);
    document.mount(parent, 32, 32);
    document.refresh(parent, 32, 32);
    auto &list = DisplayList::instance();
    bool found = false;
    for (int i = 0; i < list.commandCount(); ++i) {
      auto *cmd = list.commandAt(i);
      if (cmd->type != (mode == 2 ? DisplayCommandType::BlitImageProjected : DisplayCommandType::BlitImageScaled)) continue;
      const auto &src = mode == 2 ? static_cast<const graphics::ImageSource &>(cmd->projectedBlit)
                                  : static_cast<const graphics::ImageSource &>(cmd->scaledBlit);
      assert(src.rows && !src.pixels && src.row(292, 319).pixels[318] == pixel::fromRgb888(62, 36, 98));
      found = true;
    }
    assert(found);
    list.replayDirectDirtyRegion(0, 0, 32, 32, -1);
    std::array<pixel::native_t, 1024> snapshot{};
    for (int i = 0; i < 1024; ++i) snapshot[i] = displayPixelAt(i%32, i/32);
    std::vector<pixel::native_t> raw(319 * 293);
    for (int y = 0; y < 293; ++y)
      std::copy_n(images.source(id).row(y, 319).pixels, 319, raw.data() + y * 319);
    const int flat = images.registerBuffer(raw.data(), 319, 293);
    ImageElement(photo.id()).imageId(flat);
    document.refresh(parent, 32, 32);
    list.replayDirectDirtyRegion(0, 0, 32, 32, -1);
    for (int i = 0; i < 1024; ++i) assert(snapshot[i] == displayPixelAt(i%32, i/32));
    images.dispose(flat);
    images.dispose(id);
    photo.remove();
    document.refresh(parent, 32, 32);
    list.clear();
    assert(liveImages() == 0);
  }
  {
    std::ifstream file(std::string(argv[1]) + "/pages-4.png", std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)), {});
    auto canvas = document.createCanvas();
    canvas.style().width(32);
    canvas.style().height(32);
    document.mount(canvas, 32, 32);
    auto context = CanvasElement(canvas.id()).getContext2D();
    const int id = fragmentedImage(data);
    auto pattern = context.createPattern(id, "repeat");
    assert(pattern && pattern.tile->texels.empty());
    context.beginBatch();
    context.drawImage(id, 0, 0, 32, 32);
    context.drawImageCircle(id, 0, 0, 16, 16);
    images.dispose(id);
    context.endBatch();
    document.refresh(canvas, 32, 32);
    canvas.remove();
    document.refresh(root, 32, 32);
    DisplayList::instance().clear();
    images.releaseIdleDecodes();
    assert(pattern.sample(319 + 7, 293 + 7, false).a == 128 / 255.);
    assert(pattern.sample(318.5, 292.5, true).a == 1.);
  }
  std::puts("PASS: contiguous PNG, pixel and alpha allocation fallback, clipped replay, scaled, rounded and rotated images");
  // Equal intrinsic dimensions keep an auto-sized image in place.
  {
    auto parent = document.createView();
    parent.style().width(32);
    parent.style().height(32);
    auto icon = document.createImage();
    icon.setAttribute("src", firstPath.c_str());
    parent.appendChild(icon);
    document.mount(parent, 32, 32);
    document.refresh(parent, 32, 32);
    const auto serial = DisplayList::instance().recordSerial();
    const auto before = displayPixelAt(0, 0);
    icon.setAttribute("src", secondPath.c_str());
    assert(!treeState().displayListDirty);
    document.refresh(parent, 32, 32);
    assert(DisplayList::instance().recordSerial() == serial);
    assert(displayPixelAt(0, 0) != before);
    icon.remove();
  }
  // HTML dimensions participate in the cascade and can change after mounting.
  {
    auto sizedRoot = document.createView();
    auto sized = document.createImage();
    sized.setAttribute("src", firstPath.c_str());
    sized.setAttribute("width", "12");
    sized.setAttribute("height", "10");
    sizedRoot.appendChild(sized);
    document.mount(sizedRoot, 32, 32);
    auto &tree = Tree::instance();
    document.refresh(sizedRoot, 32, 32);
    assert(tree.node(sized.id()).layout.width == 12);
    assert(tree.node(sized.id()).layout.height == 10);
    sized.style().setProperty("width", "6px");
    sized.setAttribute("width", "22");
    sized.setAttribute("height", "14");
    document.refresh(sizedRoot, 32, 32);
    assert(tree.node(sized.id()).layout.width == 6);
    assert(tree.node(sized.id()).layout.height == 14);
    sized.removeAttribute("height");
    document.refresh(sizedRoot, 32, 32);
    assert(tree.node(sized.id()).computedStyle().height == kUnset);
    sized.remove();
  }
  // A scaled image under a translucent sibling must match ordinary
  // command replay, including after a partial redraw and an alpha change.
  {
    auto root = document.createView();
    root.style().width(32);
    root.style().height(32);
    root.style().backgroundColor(0);
    auto photo = document.createImage();
    photo.setAttribute("src", secondPath.c_str());
    auto wash = document.createView();
    wash.style().backgroundColor(0x07e0);
    for (NodeHandle node : std::array<NodeHandle, 2>{photo, wash}) {
      node.style().setProperty("position", "absolute");
      node.style().width(6);
      node.style().height(5);
      node.style().setProperty("transform", "translate(3px, 2px) scale(1)");
      root.appendChild(node);
    }
    document.mount(root, 32, 32);
    for (int opacity : {38, 144, 217}) {
      Tree::instance().setStyle(wash.id(), Property::Opacity, opacity);
      document.refresh(root, 32, 32);
      auto &list = DisplayList::instance();
      list.replay();
      const auto expected = displayPixelAt(5, 4);
      assert(expected != 0 && expected != pixel::fromRgb888(208, 208, 208));
      auto *surface = gea::platform::display::Display::canvas();
      surface->fillRect(4, 3, 3, 3, 0);
      assert(displayPixelAt(5, 4) == 0);
      list.replayDirectDirtyRegion(4, 3, 6, 5, -1);
      assert(displayPixelAt(5, 4) == expected);
    }
  }
  std::puts("PASS image lifetime: 200 toggles, overwrite, clone/remove, "
            "retained disposal, canvas batch, 100 JPEG reloads, drawn "
            "stills kept decoded");
}
