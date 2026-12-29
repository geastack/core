// SPDX-License-Identifier: Apache-2.0
// The `Files` host API (host/files.h): portable stdio/POSIX file access. File
// work runs on an internal stack so flash-backed volumes stay safe on boards
// whose app task lives in PSRAM.
#include "host/files.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>

#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#include "platform/file_cache.h"
#include "platform/internal_stack.h"

namespace gea::host {
namespace {

bool isDirectory(const std::string &path) {
  struct stat info {};
  return ::stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

bool makeOne(const std::string &path) {
#if defined(_WIN32)
  return ::_mkdir(path.c_str()) == 0 || errno == EEXIST;
#else
  return ::mkdir(path.c_str(), 0777) == 0 || errno == EEXIST;
#endif
}

bool makeAll(const std::string &path) {
  if (path.empty()) return false;
  for (std::size_t index = 1; index < path.size(); index++) {
    if (path[index] == '/') makeOne(path.substr(0, index));
  }
  makeOne(path);
  return isDirectory(path);
}

bool seek(std::FILE *file, double offset) {
#if defined(_WIN32)
  return _fseeki64(file, static_cast<long long>(offset), SEEK_SET) == 0;
#else
  return ::fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

// Where `path` lives on this host (a desktop app's "/sdcard" is a folder of its own).
std::string at(const std::string &path) { return gea::platform::storage::hostPath(path); }

template <typename Action>
auto onStack(Action action) -> decltype(action()) {
  decltype(action()) result{};
  gea::platform::onInternalStack([&] { result = action(); });
  return result;
}

}  // namespace

std::string FilesFacade::dataDirectory() const {
  static const std::string directory = [] {
    std::string path = files_platform::dataDirectory();
    if (!path.empty()) gea::platform::onInternalStack([&] { makeAll(path); });
    return path;
  }();
  return directory;
}

bool FilesFacade::makeDirectory(const std::string &path) const {
  return onStack([&] { return makeAll(at(path)); });
}

bool FilesFacade::exists(const std::string &path) const {
  return onStack([&] {
    struct stat info {};
    return !path.empty() && ::stat(at(path).c_str(), &info) == 0;
  });
}

double FilesFacade::size(const std::string &path) const {
  return onStack([&] {
    struct stat info {};
    if (path.empty() || ::stat(at(path).c_str(), &info) != 0 || S_ISDIR(info.st_mode)) return -1.0;
    return static_cast<double>(info.st_size);
  });
}

std::vector<std::uint8_t> FilesFacade::read(const std::string &path, double offset, double length) const {
  return onStack([&] {
    std::vector<std::uint8_t> bytes;
    if (path.empty() || offset < 0 || length <= 0) return bytes;
    std::FILE *file = std::fopen(at(path).c_str(), "rb");
    if (!file) return bytes;
    if (seek(file, offset)) {
      bytes.resize(static_cast<std::size_t>(length));
      bytes.resize(std::fread(bytes.data(), 1, bytes.size(), file));
    }
    std::fclose(file);
    return bytes;
  });
}

bool FilesFacade::append(const std::string &path, const std::vector<std::uint8_t> &bytes) const {
  return onStack([&] {
    std::FILE *file = path.empty() ? nullptr : std::fopen(at(path).c_str(), "ab");
    if (!file) return false;
    const std::size_t written = bytes.empty() ? 0 : std::fwrite(bytes.data(), 1, bytes.size(), file);
    const bool closed = std::fclose(file) == 0;
    return closed && written == bytes.size();
  });
}

bool FilesFacade::writeAt(const std::string &path, double offset, const std::vector<std::uint8_t> &bytes) const {
  return onStack([&] {
    if (path.empty() || offset < 0) return false;
    const std::string host = at(path);
    std::FILE *file = std::fopen(host.c_str(), "r+b");
    if (!file) file = std::fopen(host.c_str(), "w+b");
    if (!file) return false;
    bool ok = seek(file, offset);
    if (ok && !bytes.empty()) ok = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    return std::fclose(file) == 0 && ok;
  });
}

bool FilesFacade::truncate(const std::string &path, double size) const {
  return onStack([&] {
    if (path.empty() || size < 0) return false;
#if defined(_WIN32)
    std::FILE *file = std::fopen(at(path).c_str(), "r+b");
    if (!file) return false;
    const bool ok = _chsize_s(_fileno(file), static_cast<long long>(size)) == 0;
    std::fclose(file);
    return ok;
#else
    return ::truncate(at(path).c_str(), static_cast<off_t>(size)) == 0;
#endif
  });
}

bool FilesFacade::remove(const std::string &path) const {
  return onStack([&] { return !path.empty() && std::remove(at(path).c_str()) == 0; });
}

bool FilesFacade::rename(const std::string &from, const std::string &to) const {
  return onStack([&] {
    if (from.empty() || to.empty()) return false;
#if defined(_WIN32)
    std::remove(at(to).c_str());
#endif
    return std::rename(at(from).c_str(), at(to).c_str()) == 0;
  });
}

namespace files_platform {

__attribute__((weak)) std::string dataDirectory() {
#if defined(ESP_PLATFORM)
  return "/sdcard";
#else
  const char *xdg = std::getenv("XDG_DATA_HOME");
  const char *home = std::getenv("HOME");
#if defined(_WIN32)
  if (!home) home = std::getenv("APPDATA");
#endif
  std::string base = xdg && *xdg ? std::string(xdg) : home ? std::string(home) + "/.local/share" : std::string(".");
#if defined(__linux__) || defined(__APPLE__)
  std::string name = "gea-app";
#if defined(__linux__)
  if (std::FILE *comm = std::fopen("/proc/self/comm", "r")) {
    char buffer[64] = {};
    if (std::fgets(buffer, sizeof buffer, comm)) {
      name = buffer;
      while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) name.pop_back();
    }
    std::fclose(comm);
  }
#endif
  return base + "/" + name;
#else
  return base + "/gea-app";
#endif
#endif
}

}  // namespace files_platform
}  // namespace gea::host
