// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <string>
#include <string_view>

namespace gea::host {

// Reads text line by line, with std::getline's contract: the separators are
// dropped and a final newline adds no empty line. A std::istringstream would do
// the same, but it links libstdc++'s locale facets, over 100 KB on a board.
class LineReader {
 public:
  explicit LineReader(std::string_view text) : rest_(text) {}

  bool next(std::string& line) {
    if (rest_.empty()) return false;
    const auto end = rest_.find('\n');
    line.assign(rest_.substr(0, end));
    rest_.remove_prefix(end == std::string_view::npos ? rest_.size() : end + 1);
    return true;
  }

 private:
  std::string_view rest_;
};

}  // namespace gea::host
