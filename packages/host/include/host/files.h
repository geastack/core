// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gea::host {

// Byte-level file access for app code (TS `Files`, core index.d.ts): what a
// recorder spool, a resumable download or a WAV writer needs beyond the whole-
// file cache helpers (writeCacheFile/readCacheFile/readFileRange). Paths are
// plain filesystem paths; dataDirectory() is the app's own writable place.
struct FilesFacade {
  // The app's writable data directory, created on first use: Application
  // Support/<app name> on macOS, the app container on iOS, /sdcard on boards,
  // $XDG_DATA_HOME (or ~/.local/share)/<app name> elsewhere.
  std::string dataDirectory() const;
  // mkdir -p; true when the directory exists afterwards.
  bool makeDirectory(const std::string &path) const;
  bool exists(const std::string &path) const;
  // Size in bytes, or -1 when there is no such file.
  double size(const std::string &path) const;
  // Bytes from `offset`, at most `length`; fewer at the end of the file.
  std::vector<std::uint8_t> read(const std::string &path, double offset, double length) const;
  // Creates the file when missing.
  bool append(const std::string &path, const std::vector<std::uint8_t> &bytes) const;
  // Overwrites in place from `offset`, creating the file when missing.
  bool writeAt(const std::string &path, double offset, const std::vector<std::uint8_t> &bytes) const;
  bool truncate(const std::string &path, double size) const;
  bool remove(const std::string &path) const;
  bool rename(const std::string &from, const std::string &to) const;
};

inline constexpr FilesFacade Files{};

namespace files_platform {
// Platform hook; host/files.cpp holds the fallback.
std::string dataDirectory();
}  // namespace files_platform

}  // namespace gea::host
