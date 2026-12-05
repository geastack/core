// SPDX-License-Identifier: Apache-2.0
// This TU is native platform/image-store code. Boxed gea_cpp_value overloads
// are header-inline in host/image.h and compile only in generated app TUs that
// already include the JS runtime. Keep this TU runtime-free.
#ifdef GEA_CPP_VALUE_AVAILABLE
#define GEA_IMAGE_RESTORE_CPP_VALUE_AVAILABLE 1
#undef GEA_CPP_VALUE_AVAILABLE
#endif
#include "host/image.h"
#include "program.h"

#include "display.h"
#include "gea/embedded-host.h"
#include "host/fetch.h" // gea::host::fetch for fetchBytes/fetchText (WiFi tile download)
#include "image.h"
#include "platform/atomic_file.h"
#include "platform/file_cache.h"
#include "platform/internal_stack.h"

#ifdef GEA_IMAGE_RESTORE_CPP_VALUE_AVAILABLE
#define GEA_CPP_VALUE_AVAILABLE 1
#undef GEA_IMAGE_RESTORE_CPP_VALUE_AVAILABLE
#endif

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h> // _mkdir: the Windows CRT has no POSIX mkdir(path, mode)
#endif
#include <unordered_map>
#include <vector>

// Bare-metal newlib (RP2350's arm-none-eabi) ships a <dirent.h> that #errors;
// there is no directory API to list there.
#if defined(ESP_PLATFORM) || defined(__unix__) || defined(__APPLE__)
#define GEA_HOST_HAS_DIRENT 1
#include <dirent.h>
#endif

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_partition.h" // readMapArchive() reads a .pmtiles flashed to ota_1
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h" // xTaskCreateWithCaps (force internal stack)
#include "freertos/semphr.h"
#include "freertos/task.h"
#endif

namespace gea::platform::storage {
// Mount provider registered by the target at startup (null => no persistent
// storage => file cache disabled). Explicit registration (not a weak symbol)
// keeps the provider's TU linked.
namespace {
bool (*g_mount_provider)() = nullptr;
bool (*g_fallback_mount_provider)() = nullptr;
std::string (*g_read_path_provider)(const std::string &) = nullptr;
std::string (*g_path_provider)(const std::string &) = nullptr;
} // namespace
void setPathProvider(std::string (*provider)(const std::string &)) {
  g_path_provider = provider;
}
std::string hostPath(const std::string &path) {
  return g_path_provider ? g_path_provider(path) : path;
}
void setMountProvider(bool (*provider)()) { g_mount_provider = provider; }
void setFallbackMountProvider(bool (*provider)()) {
  g_fallback_mount_provider = provider;
}
void setReadPathProvider(std::string (*provider)(const std::string &)) {
  g_read_path_provider = provider;
}
static std::FILE *openRead(const std::string &path) {
  if (std::FILE *file = std::fopen(hostPath(path).c_str(), "rb"))
    return file;
  if (g_read_path_provider)
    return std::fopen(g_read_path_provider(path).c_str(), "rb");
  return nullptr;
}
bool ensureMounted() {
  auto provider =
      g_mount_provider ? g_mount_provider : g_fallback_mount_provider;
  return provider ? provider() : false;
}
} // namespace gea::platform::storage

// Optional hooks a generated program defines weakly. A COFF linker cannot pair
// a weak reference with a weak definition (each names its own default), so a
// target that links a default for every such hook (lld-link /alternatename)
// sets GEA_LINKED_HOOK_DEFAULTS and the references become ordinary ones.
#if defined(GEA_LINKED_HOOK_DEFAULTS) && GEA_LINKED_HOOK_DEFAULTS
#define GEA_PROGRAM_HOOK
#else
#define GEA_PROGRAM_HOOK __attribute__((weak))
#endif

namespace gea::host {

extern "C" bool gea_embedded_asset_lookup(const char *path,
                                          const unsigned char **data,
                                          unsigned long *length)
    GEA_PROGRAM_HOOK;

// The running program's bundled assets: a loaded program's own registry
// (program.h), then the one linked into the firmware -- UI the firmware draws
// over a program (its system layer) names the firmware's own assets.
bool programAssetLookup(const char *path, const unsigned char **data, unsigned long *length) {
  if (const auto *loaded = gea::framework::program::loaded())
    if (loaded->assetLookup && loaded->assetLookup(path, data, length)) return true;
  return gea_embedded_asset_lookup && gea_embedded_asset_lookup(path, data, length);
}

namespace {

gea::framework::graphics::ImageStore &store() {
  return gea::framework::graphics::ImageStore::instance();
}

int integer(double value) { return static_cast<int>(value); }

// Bundled-asset decodes by the asset's (stable, flash) address: see
// ImageService::loadBytesPtr and gea_host_image_dispose_assets.
std::unordered_map<const void *, int> &assetCache() {
  static std::unordered_map<const void *, int> cache;
  return cache;
}

// An absolute filesystem path: `/...`, and on Windows also a drive path
// (`C:/...`, `C:\...`) or a UNC path (`\\server\...`), which is how an
// absolute path is spelled there.
bool isAbsoluteFilePath(const char *path) {
  if (path[0] == '/')
    return true;
#if defined(_WIN32)
  if (path[0] == '\\' && path[1] == '\\')
    return true;
  const bool drive = (path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z');
  return drive && path[1] == ':' && (path[2] == '/' || path[2] == '\\');
#else
  return false;
#endif
}

// Storage is ready for `path`: an SD-card path needs the card mounted; a path
// on any other volume (the flash apps volume, /nand, SPIFFS) is read as is, so
// a board with no card slot still shows images from its own storage.
bool storageReadyFor(const std::string &path) {
  if (gea::platform::storage::ensureMounted())
    return true;
  return path.compare(0, 7, "/sdcard") != 0;
}

// mkdir -p of the parent directories in `path` (FAT/VFS); existing dirs are
// fine.
void makeParentDirs(const std::string &path) {
  for (std::size_t i = 1; i < path.size(); i++) {
    if (path[i] != '/')
      continue;
    const std::string dir = path.substr(0, i);
    if (!dir.empty()) {
#if defined(_WIN32)
      ::_mkdir(dir.c_str());
#else
      ::mkdir(dir.c_str(), 0777);
#endif
    }
  }
}

#ifdef ESP_PLATFORM
// Flash reads briefly disable the cache, so the calling task's stack must live
// in INTERNAL RAM (a PSRAM stack is inaccessible cache-off → panic). The app's
// own task runs on a PSRAM stack, so the ota_1 read runs on this short-lived
// helper task with an internal stack instead. The destination vector may be in
// PSRAM — esp_partition_read bounces external destinations through an internal
// buffer, so only the stack matters.
struct MapReadCtx {
  const esp_partition_t *p;
  std::vector<std::uint8_t> *out;
  SemaphoreHandle_t done;
};

void mapReadTask(void *arg) {
  auto *c = static_cast<MapReadCtx *>(arg);
  std::uint8_t hdr[127];
  if (esp_partition_read(c->p, 0, hdr, sizeof(hdr)) == ESP_OK &&
      hdr[0] == 0x50 && hdr[1] == 0x4d) {
    std::uint64_t off = 0;
    std::uint64_t len = 0;
    for (int i = 7; i >= 0; i--) {
      off = off * 256 + hdr[56 + i]; // tile_data_offset (u64 LE @56)
      len = len * 256 + hdr[64 + i]; // tile_data_length (u64 LE @64)
    }
    const std::uint64_t total = off + len;
    if (total > 0 && total <= c->p->size) {
      c->out->resize(static_cast<std::size_t>(total));
      if (esp_partition_read(c->p, 0, c->out->data(),
                             static_cast<std::size_t>(total)) != ESP_OK)
        c->out->clear();
    }
  }
  xSemaphoreGive(c->done);
  vTaskDeleteWithCaps(nullptr); // matches xTaskCreateWithCaps allocation
}
#endif

std::vector<std::uint8_t> readWholeFile(const std::string &path) {
  std::vector<std::uint8_t> out;
  std::FILE *f = gea::platform::storage::openRead(path);
  if (!f)
    return out;
  std::fseek(f, 0, SEEK_END);
  const long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (size > 0) {
    out.resize(static_cast<std::size_t>(size));
    const std::size_t got = std::fread(out.data(), 1, out.size(), f);
    out.resize(got);
  }
  std::fclose(f);
  return out;
}

} // namespace

double ImageService::loadBytes(std::vector<std::uint8_t> bytes) const {
  const int id =
      store().decode(bytes.data(), static_cast<int>(bytes.size()), -1);
  return static_cast<double>(id);
}

double ImageService::loadBytesOpaque(std::vector<std::uint8_t> bytes) const {
  const int id =
      store().decodeOpaque(bytes.data(), static_cast<int>(bytes.size()), -1);
  return static_cast<double>(id);
}

double ImageService::loadBytesPtr(const std::uint8_t *data,
                                  std::size_t length) const {
  if (!data || length == 0)
    return -1.0;
  // One decode per asset; an <img> that remounts reuses the same slot instead
  // of leaking a fresh decode each time. The embedded symbol address is stable,
  // so it's a safe cache key.
  auto &cache = assetCache();
  const auto cached = cache.find(data);
  if (cached != cache.end())
    return static_cast<double>(cached->second);
  // Embedded-asset bytes live in flash at a stable address: defer the
  // decode to first draw so boot only pays for visible images.
  const int id = store().decodeDeferred(data, static_cast<int>(length), -1);
  cache.emplace(data, id);
  return static_cast<double>(id);
}

double ImageService::loadAssetPath(const char *path) const {
  if (!path)
    return -1.0;
  // First: a bundled/flash asset (the common <img src="/logo.png"> case).
  {
    const unsigned char *data = nullptr;
    unsigned long length = 0;
    if (programAssetLookup(path, &data, &length))
      return loadBytesPtr(data, static_cast<std::size_t>(length));
  }
  // Fallback: an absolute filesystem path (e.g. an EPUB cover extracted to the
  // SD card). Lets `<img src="/sdcard/...">` show runtime images through the
  // framework's own decode/render path instead of only bundled assets.
  if (isAbsoluteFilePath(path))
    return loadFile(std::string(path));
  return -1.0;
}

double ImageService::loadFile(const std::string &path) const {
  const std::vector<std::uint8_t> bytes = readFile(path);
  if (bytes.empty())
    return -1.0;
  return static_cast<double>(
      store().decode(bytes.data(), static_cast<int>(bytes.size()), -1));
}

double ImageService::loadFileOpaque(const std::string &path) const {
  const std::vector<std::uint8_t> bytes = readFile(path);
  if (bytes.empty())
    return -1.0;
  return static_cast<double>(
      store().decodeOpaque(bytes.data(), static_cast<int>(bytes.size()), -1));
}

bool ImageService::writeFile(const std::string &path,
                             const std::vector<std::uint8_t> &bytes) const {
  bool result = false;
  gea::platform::onInternalStack([&] {
    if (path.empty() || bytes.empty() ||
        !storageReadyFor(path))
      return;
    const std::string host = gea::platform::storage::hostPath(path);
    makeParentDirs(host);
    gea::platform::storage::FileOperations files;
    result = gea::platform::storage::writeFileAtomically(host, bytes, files);
  });
  return result;
}

bool ImageService::removeFile(const std::string &path) const {
  bool result = false;
  gea::platform::onInternalStack([&] {
    if (!path.empty() && storageReadyFor(path))
      result = std::remove(gea::platform::storage::hostPath(path).c_str()) == 0;
  });
  return result;
}

std::vector<std::uint8_t>
ImageService::readFile(const std::string &path) const {
  std::vector<std::uint8_t> result;
  gea::platform::onInternalStack([&] {
    if (!path.empty() && storageReadyFor(path))
      result = readWholeFile(path);
  });
  return result;
}

std::vector<std::uint8_t>
ImageService::fetchBytes(const std::string &url) const {
  // Synchronous HTTP GET over WiFi (blocks the calling task until the body is
  // in), returning the raw bytes — e.g. one MVT tile. Empty when WiFi is down
  // or the request fails.
  return gea::host::fetch(url).body;
}

std::string ImageService::fetchText(const std::string &url) const {
  return gea::host::fetch(url).text();
}

std::vector<std::uint8_t> ImageService::readFileRange(const std::string &path,
                                                      double offset,
                                                      double length) const {
  std::vector<std::uint8_t> out;
  gea::platform::onInternalStack([&] {
    if (path.empty() || offset < 0 || length <= 0 ||
        !storageReadyFor(path))
      return;
    std::FILE *f = gea::platform::storage::openRead(path);
    if (!f)
      return;
    if (std::fseek(f, static_cast<long>(offset), SEEK_SET) == 0) {
      out.resize(static_cast<std::size_t>(length));
      out.resize(std::fread(out.data(), 1, out.size(), f));
    }
    std::fclose(f);
  });
  return out;
}

std::string ImageService::listFiles(const std::string &path) const {
  std::string out;
  gea::platform::onInternalStack([&] {
    if (path.empty() || !storageReadyFor(path))
      return;
#ifdef GEA_HOST_HAS_DIRENT
    const std::string host = gea::platform::storage::hostPath(path);
    DIR *dir = opendir(host.c_str());
    if (!dir)
      return;
    while (const dirent *entry = readdir(dir)) {
      if (entry->d_name[0] == '.')
        continue;
      bool regular = entry->d_type == DT_REG;
      if (entry->d_type == DT_UNKNOWN) {
        struct stat st{};
        const std::string full = host + "/" + entry->d_name;
        regular = stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode);
      }
      if (!regular)
        continue;
      if (!out.empty())
        out += '\n';
      out += entry->d_name;
    }
    closedir(dir);
#endif
  });
  return out;
}

std::vector<std::uint8_t> ImageService::readMapArchive() const {
  // Read a .pmtiles archive flashed (via esptool) into the spare ota_1 app
  // partition — a reliable USB path that doesn't depend on the SD card or the
  // lossy serial console. Returns exactly the archive's bytes (its size comes
  // from the PMTiles header: tile_data_offset + tile_data_length). Empty off
  // esp32 or when no valid archive is present.
#ifdef ESP_PLATFORM
  const esp_partition_t *p = esp_partition_find_first(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
  if (!p)
    return {};
  std::vector<std::uint8_t> out;
  SemaphoreHandle_t done = xSemaphoreCreateBinary();
  if (!done)
    return {};
  MapReadCtx ctx{p, &out, done};
  TaskHandle_t task = nullptr;
  // 8 KB INTERNAL-RAM stack: a flash read disables the cache, so the reading
  // task's stack must not be in PSRAM (the app's own task stack is).
  if (xTaskCreateWithCaps(&mapReadTask, "map_read", 8192, &ctx, 6, &task,
                          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) == pdPASS) {
    xSemaphoreTake(done, portMAX_DELAY);
  }
  vSemaphoreDelete(done);
  return out;
#else
  return {};
#endif
}

void ImageService::draw(double id, double x, double y) const {
  const int slot = integer(id);
  const gea::framework::graphics::pixel::native_t *pixels =
      store().currentPixels(slot);
  if (!pixels)
    return;

  const unsigned char *alpha = store().currentAlpha(slot);
  const int width = store().width(slot);
  const int height = store().height(slot);
  gea::platform::display::Display::blitImage(pixels, alpha, width, height,
                                             integer(x), integer(y));
}

double ImageService::width(double id) const {
  return static_cast<double>(store().width(integer(id)));
}

double ImageService::height(double id) const {
  return static_cast<double>(store().height(integer(id)));
}

double ImageService::frameCount(double id) const {
  return static_cast<double>(store().frameCount(integer(id)));
}

bool ImageService::isAnimated(double id) const {
  return store().isAnimated(integer(id));
}

void ImageService::setPlaying(double id, double playing) const {
  store().setPlaying(integer(id), playing != 0.0);
}

void ImageService::seek(double id, double frame) const {
  store().seek(integer(id), integer(frame));
}

bool ImageService::advance(double id, double deltaMs) const {
  return store().advance(integer(id), integer(deltaMs));
}

void ImageService::dispose(double id) const { store().dispose(integer(id)); }

GeaEmbeddedImage ImageService::make(double id) const {
  const int slot = integer(id);
  GeaEmbeddedImage handle;
  handle.id = slot;
  handle.width = store().width(slot);
  handle.height = store().height(slot);
  handle.frameCount = store().frameCount(slot);
  handle.isAnimated = store().isAnimated(slot);
  return handle;
}

bool GeaEmbeddedImage::decode() const {
  return store().currentPixels(id) != nullptr;
}
void GeaEmbeddedImage::play() const { store().setPlaying(id, true); }
void GeaEmbeddedImage::pause() const { store().setPlaying(id, false); }
void GeaEmbeddedImage::seek(int frame) const { store().seek(id, frame); }
void GeaEmbeddedImage::dispose() const { store().dispose(id); }

} // namespace gea::host

// Drops every bundled-asset decode: each slot is disposed (now, or when the
// last node showing it lets go) and the next load of that asset decodes into a
// fresh slot. For a program that unloads one screen's images to show
// another's, so the asset cache does not keep every image it ever showed.
extern "C" void gea_host_image_dispose_assets() {
  auto &cache = gea::host::assetCache();
  for (const auto &entry : cache) gea::host::store().dispose(entry.second);
  cache.clear();
}

extern "C" double gea_host_image_load_asset_path(const char *path) {
  return gea::host::image.loadAssetPath(path);
}

// The src loader owns filesystem decodes only until the node takes its pin.
// Bundled decodes remain in the stable flash-asset cache.
extern "C" double gea_host_image_acquire_asset_path(const char *path, bool *owned) {
  *owned = false;
  if (!path) return -1.0;
  {
    const unsigned char *data = nullptr;
    unsigned long length = 0;
    if (gea::host::programAssetLookup(path, &data, &length))
      return gea::host::image.loadBytesPtr(data, length);
  }
  if (!gea::host::isAbsoluteFilePath(path)) return -1.0;
  const int id = static_cast<int>(gea::host::image.loadFile(path));
  auto &images = gea::framework::graphics::ImageStore::instance();
  if (id >= 0 && images.retain(id)) {
    *owned = true;
    images.dispose(id);
  }
  return id;
}
