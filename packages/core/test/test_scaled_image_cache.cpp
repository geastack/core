#include "display.h"
#include "canvas.h"
#include "display_present.h"
#include "host/image.h"
#include "image.h"
#include "native_test_harness.h"
#include "platform/file_cache.h"
#include "ui/canvas_element.h"
#include "ui/document.h"
#include "ui/image.h"
#include "ui/internal.h"
#include "ui/tree_internal.h"
#include "ui/tree_state.h"

#include <array>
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

static bool mounted() { return true; }

// An 8x8 gray gradient in the host's raw GTHM format.
static void writeGradientImage(const std::string &path) {
  std::vector<std::uint8_t> bytes{'G', 'T', 'H', 'M', 8, 0, 8, 0};
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      bytes.push_back(static_cast<std::uint8_t>(x * 28 + y * 3));
  assert(gea::host::image.writeFile(path, bytes));
}

// A magnified image is resampled once into a cached copy (ImageStore::
// scaledPixels) and blitted from it. The copy must hold exactly what the
// canvas's own scaled filter would have drawn.
int main(int argc, char **argv) {
  assert(argc == 2);
  const std::string path = std::string(argv[1]) + "/scaled-image-cache.gthm";
  gea::platform::storage::setMountProvider(mounted);
  writeGradientImage(path);
  resetNativeHost();
  setNativeDisplaySize(32, 32);
  setViewportMetrics(32, 32, 1);
  auto &document = Document::instance();
  auto &images = graphics::ImageStore::instance();
  auto root = document.createView();
  root.style().width(32);
  root.style().height(32);
  root.style().backgroundColor(pixel::fromRgb888(0, 0, 0));
  auto image = document.createImage();
  image.style().width(13);
  image.style().height(11);
  image.setAttribute("src", path.c_str());
  root.appendChild(image);
  document.mount(root, 32, 32);
  document.refresh(root, 32, 32);

  int id = -1;
  for (int slot = 0; slot < graphics::kImageMax; ++slot)
    if (images.width(slot) == 8 && images.height(slot) == 8) id = slot;
  assert(id >= 0);

  const pixel::native_t *cached = nullptr;
  const std::uint8_t *cachedAlpha = nullptr;
  assert(images.scaledPixels(id, 13, 11, &cached, &cachedAlpha));
  assert(cached && images.idForPixels(cached) == id);
  // One variant per size: asking again returns the same copy.
  const pixel::native_t *again = nullptr;
  const std::uint8_t *againAlpha = nullptr;
  assert(images.scaledPixels(id, 13, 11, &again, &againAlpha) && again == cached);
  // Minification is the canvas's nearest copy already and is not cached.
  assert(!images.scaledPixels(id, 4, 4, &again, &againAlpha));

  bool usesCopy = false;
  const auto &list = DisplayList::instance();
  for (int i = 0; i < list.commandCount(); ++i) {
    const auto &command = *list.commandAt(i);
    if (command.type == DisplayCommandType::BlitImage && command.blit.pixels == cached) usesCopy = true;
    assert(command.type != DisplayCommandType::BlitImageScaled);
  }
  assert(usesCopy);

  // The reference: the canvas's scaled filter from the original pixels.
  auto *canvas = gea::platform::display::Display::canvas();
  canvas->drawImage(images.currentPixels(id), images.currentAlpha(id), 8, 8, 16, 16, 13, 11);
  for (int y = 0; y < 11; ++y)
    for (int x = 0; x < 13; ++x) {
      if (displayPixelAt(x, y) != displayPixelAt(16 + x, 16 + y))
        std::fprintf(stderr, "FAIL (%d,%d): cached=%x canvas=%x\n", x, y,
                     static_cast<unsigned>(displayPixelAt(x, y)),
                     static_cast<unsigned>(displayPixelAt(16 + x, 16 + y)));
      assert(displayPixelAt(x, y) == displayPixelAt(16 + x, 16 + y));
    }

  // Disposing the image frees its copies with it.
  image.remove();
  document.refresh(root, 32, 32);
  std::printf("scaled image cache: ok\n");
  return 0;
}
