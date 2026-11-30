// SPDX-License-Identifier: Apache-2.0
// The `Opus` host API (host/opus.h). Decoding itself is the platform's
// (host/opus_apple.mm); hosts without a decoder report supported() == false.
#include "host/opus.h"

namespace gea::host {

bool OpusFacade::supported() const { return opus_platform::supported(); }

double OpusFacade::createDecoder(double sampleRate, double channels) const {
  const int rate = static_cast<int>(sampleRate);
  const int count = static_cast<int>(channels);
  if (rate < 8000 || rate > 48000 || count < 1 || count > 2) return 0;
  return opus_platform::createDecoder(rate, count);
}

std::vector<std::uint8_t> OpusFacade::decode(double decoder, const std::vector<std::uint8_t> &packets) const {
  return opus_platform::decode(static_cast<int>(decoder), packets);
}

void OpusFacade::destroyDecoder(double decoder) const { opus_platform::destroyDecoder(static_cast<int>(decoder)); }

namespace opus_platform {

__attribute__((weak)) bool supported() { return false; }
__attribute__((weak)) int createDecoder(int, int) { return 0; }
__attribute__((weak)) std::vector<std::uint8_t> decode(int, const std::vector<std::uint8_t> &) { return {}; }
__attribute__((weak)) void destroyDecoder(int) {}

}  // namespace opus_platform
}  // namespace gea::host
