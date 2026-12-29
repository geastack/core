// SPDX-License-Identifier: Apache-2.0
// The `Opus` host API (host/opus.cpp). Where a decoder exists (Apple hosts) a
// CELT silence frame decodes to 20 ms of zero PCM per packet (the first call
// loses the 2.5 ms decoder delay, which AudioToolbox trims); elsewhere the
// API reports unsupported and never hands out a decoder.
#include "host/opus.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

#if defined(__APPLE__)
// The Apple host backend (linked in by the runner on Apple hosts) needs these.
__asm__(".linker_option \"-framework\", \"Foundation\"");
__asm__(".linker_option \"-framework\", \"AVFoundation\"");
__asm__(".linker_option \"-framework\", \"AudioToolbox\"");
#endif

using gea::host::Opus;

namespace {

int failures = 0;

void check(bool condition, const char *what) {
  if (!condition) {
    std::fprintf(stderr, "FAIL %s\n", what);
    failures++;
  }
}

// TOC 0xF8: config 31 (CELT fullband, 20 ms), mono, one frame; the payload
// is the canonical digital-silence frame.
const std::vector<std::uint8_t> silence = {0xF8, 0xFF, 0xFE};

std::vector<std::uint8_t> framed(int count) {
  std::vector<std::uint8_t> out;
  for (int index = 0; index < count; index++) {
    out.push_back(static_cast<std::uint8_t>(silence.size() & 0xFF));
    out.push_back(static_cast<std::uint8_t>(silence.size() >> 8));
    out.insert(out.end(), silence.begin(), silence.end());
  }
  return out;
}

}  // namespace

int main() {
  check(Opus.createDecoder(44100.5, 1) == 0 || Opus.supported(), "fractional rate");
  check(Opus.createDecoder(4000, 1) == 0, "rate below 8 kHz is refused");
  check(Opus.createDecoder(96000, 1) == 0, "rate above 48 kHz is refused");
  check(Opus.createDecoder(48000, 3) == 0, "three channels are refused");

  if (!Opus.supported()) {
    check(Opus.createDecoder(48000, 1) == 0, "unsupported host hands out no decoder");
    check(Opus.decode(0, framed(1)).empty(), "unsupported host decodes nothing");
    Opus.destroyDecoder(0);
    if (failures == 0) std::printf("PASS opus (unsupported on this host)\n");
    return failures == 0 ? 0 : 1;
  }

  const double mono = Opus.createDecoder(48000, 1);
  check(mono != 0, "mono 48 kHz decoder");
  const std::vector<std::uint8_t> one = Opus.decode(mono, framed(1));
  check(!one.empty() && one.size() < 960 * 2, "first frame is 20 ms less the decoder delay");
  const std::vector<std::uint8_t> three = Opus.decode(mono, framed(3));
  check(three.size() == 3 * 960 * 2, "three frames decode back to back");
  int loudest = 0;
  for (std::size_t index = 0; index + 1 < three.size(); index += 2) {
    const int sample = static_cast<std::int16_t>(three[index] | (three[index + 1] << 8));
    loudest = std::max(loudest, std::abs(sample));
  }
  check(loudest <= 1, "silence decodes to silence");
  check(Opus.decode(mono, {}).empty(), "no packets, no PCM");
  std::vector<std::uint8_t> truncated = framed(1);
  truncated.pop_back();
  check(Opus.decode(mono, truncated).empty(), "a truncated packet is skipped");
  Opus.destroyDecoder(mono);

  const double stereo = Opus.createDecoder(48000, 2);
  check(stereo != 0, "stereo 48 kHz decoder");
  Opus.decode(stereo, framed(1));
  check(Opus.decode(stereo, framed(1)).size() == 960 * 2 * 2, "mono packet upmixes to interleaved stereo");
  Opus.destroyDecoder(stereo);

  const double narrow = Opus.createDecoder(16000, 1);
  check(narrow != 0, "16 kHz decoder");
  Opus.decode(narrow, framed(1));
  check(Opus.decode(narrow, framed(1)).size() == 320 * 2, "20 ms at 16 kHz is 320 samples");
  Opus.destroyDecoder(narrow);

  if (failures == 0) std::printf("PASS opus (AudioToolbox, mono/stereo/16 kHz)\n");
  return failures == 0 ? 0 : 1;
}
