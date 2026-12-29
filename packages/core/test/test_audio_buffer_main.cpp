#include "gea/embedded-host.h"
namespace gea::embedded::ui {
template <typename T> class Signal;
}
#define GEA_HOST_DECLARED 1
#include "gea_runtime.h"
#include "audio_stream.h"
#include <cassert>
#include <cmath>
#include <limits>
#include <future>
#include <thread>

namespace {
std::vector<std::int16_t> played;
gea::platform::audio::PcmStreamMixer mixer;
bool attach = false;
int playedRate = 0;
int playedChannels = 0;
} // namespace
namespace gea::platform::audio {
bool AudioSystem::playPcm(const std::int16_t *data, std::size_t count, int rate,
                          int channels) {
  assert(!attach);
  played.assign(data, data + count);
  playedRate = rate;
  playedChannels = channels;
  return true;
}
std::uint64_t AudioSystem::playPcmClip(const std::int16_t *data, std::size_t count, int rate, int channels) {
  if (!attach) return playPcm(data, count, rate, channels) ? UINT64_MAX : 0;
  return mixer.addClip(data, count, channels, rate, deviceSampleRate);
}
void AudioSystem::stopPcmStream(std::uint64_t id) { mixer.remove(id); }
void AudioSystem::stopPlayback() { mixer.clear(); }
} // namespace gea::platform::audio
int main() {
  gea::host::AudioContext context;
  gea::host::AudioBuffer missingBuffer;
  assert(!static_cast<bool>(missingBuffer) && missingBuffer == nullptr);
  auto buffer = context.createBuffer(2, 4, 44100);
  assert(static_cast<bool>(buffer) && buffer != nullptr);
  assert(buffer.getLength() == 4 && buffer.getNumberOfChannels() == 2);
  assert(buffer.getDuration() == 4.0 / 44100);
  auto left = buffer.getChannelData(0);
  auto right = buffer.getChannelData(1);
  for (std::size_t i = 0; i < 4; ++i)
    assert(left->data()[i] == 0);
  left->data()[0] = -1;
  left->data()[1] = 123.0f / 32768;
  gea::host::AudioBufferSourceNode missing;
  assert(!static_cast<bool>(missing) && missing == nullptr);
  auto source = context.createBufferSource();
  assert(static_cast<bool>(source) && source != nullptr);
  assert(!source.connected);
  auto sourceCopy = source;
  assert(static_cast<bool>(sourceCopy));
  source.buffer = buffer;
  left->data()[2] = 2;
  left->data()[3] = std::numeric_limits<float>::quiet_NaN();
  auto values = gea::makeRef<gea::TypedArray<float>>(2);
  values->data()[0] = 0.5f;
  values->data()[1] = -0.5f;
  buffer.copyToChannel(values, 1, 2);
  auto destination = gea::makeRef<gea::TypedArray<float>>(3);
  destination->data()[2] = 7;
  buffer.copyFromChannel(destination, 1, 2);
  assert(destination->data()[0] == 0.5f && destination->data()[1] == -0.5f &&
         destination->data()[2] == 7);
  source.connect(gea::host::AudioDestinationNode(1.0));
  source.start();
  assert(playedRate == 44100 && playedChannels == 2);
  assert((played == std::vector<std::int16_t>{-32768, 0, 123, 0, 32767, 16384,
                                              0, -16384}));
  gea::host::AudioBuffer decoded({-123, 123}, 44100, 1);
  assert(static_cast<bool>(decoded) && decoded != nullptr);
  auto decodedCopy = decoded;
  decoded.getChannelData(0)->data()[0] = 321.0f / 32768;
  assert(decodedCopy.pcmSamples()[0] == 321);
  source.stop();
  assert(static_cast<bool>(source) && source != nullptr);
  // At device rate, start must submit a snapshot without waiting for output.
  attach = true;
  played.clear();
  auto clip = context.createBufferSource();
  clip.buffer = gea::host::AudioBuffer({123, -456, 789}, gea::platform::audio::deviceSampleRate, 1);
  clip.connect(gea::host::AudioDestinationNode(1.0));
  clip.start();
  assert(played.empty() && mixer.active());
  clip.buffer.getChannelData(0)->data()[0] = 0;
  std::int16_t out[4]{};
  assert(mixer.mix(out, 2) == 2);
  assert(out[0] == 123 && out[1] == 123 && out[2] == -456 && out[3] == -456);
  mixer.didWrite(true);
  assert(mixer.active());
  {
    auto other = context.createBufferSource();
    other.buffer = gea::host::AudioBuffer({5, -6}, gea::platform::audio::deviceSampleRate, 2);
    other.connect(gea::host::AudioDestinationNode(1.0));
    other.start();
  }
  std::fill_n(out, 4, 0);
  assert(mixer.mix(out, 2) == 1 && out[0] == 794 && out[1] == 783);
  mixer.didWrite(true);
  assert(!mixer.active());
  auto stream = mixer.add([](std::int16_t *, std::size_t) -> std::size_t { return 0; });
  clip.stop();
  assert(mixer.active());
  auto pending = context.createBufferSource();
  pending.buffer = clip.buffer;
  pending.connect(gea::host::AudioDestinationNode(1.0));
  pending.start();
  auto alias = pending;
  alias.stop();
  assert(mixer.mix(out, 2) == 0 && mixer.active());
  mixer.remove(stream);
  assert(!mixer.active());
  // Stall the consumer between pulling PCM and acknowledging the write.
  // Submitting and cancelling sources must not depend on device progress.
  std::promise<void> pulled, resume;
  pending.start();
  std::thread consumer([&] {
    std::int16_t frame[2]{};
    assert(mixer.mix(frame, 1) == 1);
    pulled.set_value();
    auto status = resume.get_future().wait_for(std::chrono::seconds(3));
    mixer.didWrite(true);
    assert(status == std::future_status::ready);
  });
  pulled.get_future().wait();
  pending.stop();
  auto slow = context.createBufferSource();
  slow.buffer = gea::host::AudioBuffer({0, 1000, 2000}, gea::platform::audio::deviceSampleRate / 2, 1);
  slow.connect(gea::host::AudioDestinationNode(1.0));
  slow.start();
  resume.set_value();
  consumer.join();
  // Split at a fractional source position to catch resampler phase resets.
  const int expected[] = {0, 500, 1000, 1500, 2000, 2000};
  for (int block = 0; block < 2; ++block) {
    std::int16_t frames[6]{};
    assert(mixer.mix(frames, 3) == 3);
    for (int i = 0; i < 6; ++i)
      assert(frames[i] == expected[block * 3 + i / 2]);
    mixer.didWrite(true);
  }
  assert(!mixer.active() && played.empty());
  const std::int16_t fast[] = {32000, -32000, 0, 0, 42, -42, 0, 0};
  assert(mixer.addClip(fast, 8, 2, 48000, 24000));
  std::int16_t saturated[] = {1000, -1000, 0, 0};
  assert(mixer.mix(saturated, 2) == 2);
  assert(saturated[0] == 32767 && saturated[1] == -32768);
  assert(saturated[2] == 42 && saturated[3] == -42);
  mixer.didWrite(true);
  assert(!mixer.active());
  assert(mixer.addClip(fast, 8, 2, 48000, 48000));
  assert(mixer.mix(out, 1) == 1);
  mixer.didWrite(false);
  assert(!mixer.active());
  bool threw = false;
  try {
    buffer.getChannelData(2);
  } catch (const std::out_of_range &) {
    threw = true;
  }
  assert(threw);
  threw = false;
  try {
    context.createBuffer(0, 4, 44100);
  } catch (const std::invalid_argument &) {
    threw = true;
  }
  assert(threw);
  threw = false;
  try {
    buffer.copyToChannel(values, 0, 4);
  } catch (const std::out_of_range &) {
    threw = true;
  }
  assert(threw);
}
