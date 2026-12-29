// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <vector>

namespace gea::host {

// Opus decoding for app code (TS `Opus`, core index.d.ts): turns a stream of
// Opus packets (the 48 kHz codec every Bluetooth voice recorder and WebRTC
// peer speaks) into 16-bit PCM. A decoder keeps its state between calls, so a
// stream decoded batch by batch has no seams.
//
// Packets go in length-prefixed: each one a 16-bit little-endian byte count
// followed by the packet. PCM comes out little-endian, interleaved, at the
// decoder's sample rate. Apple hosts decode with AudioToolbox; elsewhere
// supported() is false and decoders are never created (handle 0).
struct OpusFacade {
  bool supported() const;
  double createDecoder(double sampleRate, double channels) const;
  std::vector<std::uint8_t> decode(double decoder, const std::vector<std::uint8_t> &packets) const;
  void destroyDecoder(double decoder) const;
};

inline constexpr OpusFacade Opus{};

namespace opus_platform {
// Platform hooks; host/opus.cpp holds weak fallbacks.
bool supported();
int createDecoder(int sampleRate, int channels);
std::vector<std::uint8_t> decode(int decoder, const std::vector<std::uint8_t> &packets);
void destroyDecoder(int decoder);
}  // namespace opus_platform

}  // namespace gea::host
