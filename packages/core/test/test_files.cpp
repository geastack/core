// SPDX-License-Identifier: Apache-2.0
// The `Files` host API (host/files.cpp): create, append, overwrite in place,
// ranged reads, truncate, rename and remove inside a test directory, plus the
// platform data directory.
#include "host/files.h"

#include <cstdio>
#include <string>
#include <vector>

namespace gea::platform::storage {
std::string hostPath(const std::string &path) { return path; }
}

#if defined(__APPLE__)
// The Apple host backend (linked in by the runner on Apple hosts) needs these.
__asm__(".linker_option \"-framework\", \"Foundation\"");
#endif

using gea::host::Files;

namespace {

int failures = 0;

void check(bool condition, const char *what) {
  if (!condition) {
    std::fprintf(stderr, "FAIL %s\n", what);
    failures++;
  }
}

std::vector<std::uint8_t> bytes(const std::string &text) { return {text.begin(), text.end()}; }

std::string text(const std::vector<std::uint8_t> &data) { return {data.begin(), data.end()}; }

}  // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: files <scratch-dir>\n");
    return 2;
  }
  const std::string root = std::string(argv[1]) + "/files-test/nested/dir";
  const std::string file = root + "/data.bin";
  const std::string moved = root + "/moved.bin";
  Files.remove(file);
  Files.remove(moved);

  check(Files.makeDirectory(root), "makeDirectory creates nested directories");
  check(Files.exists(root), "exists sees the directory");
  check(!Files.exists(file), "missing file does not exist");
  check(Files.size(file) == -1, "size of a missing file is -1");
  check(Files.read(file, 0, 16).empty(), "read of a missing file is empty");

  check(Files.append(file, bytes("hello")), "append creates the file");
  check(Files.append(file, bytes(" world")), "append extends the file");
  check(Files.size(file) == 11, "size after appends");
  check(text(Files.read(file, 0, 100)) == "hello world", "read whole file");
  check(text(Files.read(file, 6, 3)) == "wor", "ranged read");
  check(text(Files.read(file, 9, 100)) == "ld", "read clipped at end of file");
  check(Files.read(file, 50, 4).empty(), "read past end is empty");

  check(Files.writeAt(file, 0, bytes("HELLO")), "writeAt overwrites in place");
  check(text(Files.read(file, 0, 100)) == "HELLO world", "writeAt kept the tail");
  check(Files.writeAt(file, 11, bytes("!")), "writeAt at the end extends");
  check(Files.size(file) == 12, "size after writeAt extension");

  check(Files.truncate(file, 5), "truncate");
  check(text(Files.read(file, 0, 100)) == "HELLO", "contents after truncate");

  check(Files.rename(file, moved), "rename");
  check(!Files.exists(file) && Files.exists(moved), "rename moved the file");
  check(text(Files.read(moved, 0, 100)) == "HELLO", "renamed contents");

  check(Files.remove(moved), "remove");
  check(!Files.exists(moved), "removed file is gone");
  check(!Files.remove(moved), "remove of a missing file fails");

  const std::string data = Files.dataDirectory();
  check(!data.empty(), "dataDirectory is set");
  check(Files.exists(data), "dataDirectory exists after first use");

  if (failures == 0) std::printf("PASS files (dataDirectory=%s)\n", data.c_str());
  return failures == 0 ? 0 : 1;
}
