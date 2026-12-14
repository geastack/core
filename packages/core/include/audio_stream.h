// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <vector>

namespace gea::platform::audio {

// A running Web Audio context keeps a compatible output open between
// sources. This never opens hardware for an input-only graph. Multiple
// contexts may share the same device, so closing one must not evict another.
class OutputSession {
 public:
  OutputSession() { setRunning(true); }
  ~OutputSession() { setRunning(false); }
  OutputSession(const OutputSession&) = delete;
  OutputSession& operator=(const OutputSession&) = delete;
  void setRunning(bool running) {
    if (running_.exchange(running) == running) return;
    if (running) ++users_;
    else --users_;
  }
  static bool active() { return users_.load() != 0; }

 private:
  std::atomic<bool> running_{false};
  inline static std::atomic<unsigned> users_{0};
};

// The RTC decoder supplies 16 kHz mono PCM. Pulling from independent readers
// avoids copying every incoming packet into another playback queue. A source
// is mono (one sample a frame, played on both sides) or stereo (interleaved
// left/right frames, each side on its own).
class PcmStreamMixer {
 public:
  // (out, frames) -> frames written; a stereo source writes 2 samples a frame.
  using Pull = std::function<std::size_t(std::int16_t*, std::size_t)>;
  using Handle = std::uint64_t;
  static constexpr std::size_t chunkFrames = 512;

  Handle add(Pull pull, int channels = 1) {
    if (!pull || (channels != 1 && channels != 2)) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    const auto id = ++next_;
    sources_.emplace(id, Source{std::move(pull), channels == 2});
    return id;
  }
  Handle addClip(const std::int16_t* samples, std::size_t count, int channels, int rate, int outputRate) {
    if (!samples || !count || channels < 1 || channels > 32 || count % channels ||
        rate <= 0 || outputRate <= 0) return 0;
    Source source{};
    source.clip.assign(samples, samples + count);
    source.channels = channels;
    source.rate = rate;
    source.outputRate = outputRate;
    std::lock_guard<std::mutex> lock(mutex_);
    const auto id = ++next_;
    sources_.emplace(id, std::move(source));
    return id;
  }
  void remove(Handle id) { std::lock_guard<std::mutex> lock(mutex_); sources_.erase(id); }
  void clear() { std::lock_guard<std::mutex> lock(mutex_); sources_.clear(); }
  bool active() const { std::lock_guard<std::mutex> lock(mutex_); return !sources_.empty(); }
  bool settled(Handle id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = sources_.find(id);
    return it == sources_.end() || (!it->second.inFlight && !it->second.failed);
  }
  // Called by the sole output consumer AFTER its driver write returns. A
  // reader being empty only proves its last block was pulled, not submitted.
  void didWrite(bool success) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = sources_.begin(); it != sources_.end();) {
      auto& source = it->second;
      if (source.channels && (source.offset == source.clip.size() || (source.inFlight && !success))) {
        it = sources_.erase(it);
        continue;
      }
      ++it;
      if (source.inFlight && !success) source.failed = true;
      source.inFlight = false;
    }
  }

  // Mix into existing stereo samples (e.g. oscillator output). Return the
  // frames actually read: a short network packet must not acquire silence
  // padding that lengthens speech and accumulates latency.
  std::size_t mix(std::int16_t* stereo, std::size_t frames) {
    frames = std::min(frames, chunkFrames);
    std::array<std::int16_t, chunkFrames * 2> pcm;
    std::size_t available = 0;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [id, source] : sources_) {
      if (source.channels) {
        const auto count = source.mixClip(stereo, frames);
        source.inFlight = source.inFlight || count > 0;
        available = std::max(available, count);
        continue;
      }
      const auto count = std::min(frames, source.pull(pcm.data(), frames));
      source.inFlight = source.inFlight || count > 0;
      available = std::max(available, count);
      for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t channel = 0; channel < 2; ++channel) {
          const auto sample = source.stereo ? pcm[i * 2 + channel] : pcm[i];
          const auto sum = static_cast<int>(stereo[i * 2 + channel]) + sample;
          stereo[i * 2 + channel] = static_cast<std::int16_t>(std::clamp(sum, -32768, 32767));
        }
      }
    }
    return available;
  }
 private:
  mutable std::mutex mutex_;
  struct Source {
    Pull pull;
    bool stereo = false;
    bool inFlight = false;
    bool failed = false;
    std::vector<std::int16_t> clip{};
    std::size_t offset = 0;
    std::size_t channels = 0;
    unsigned rate = 0, outputRate = 0, phase = 0;

    // Run on the output consumer. Keep fractional source position across
    // chunks and use the same first-two-channel mapping as the PCM driver.
    std::size_t mixClip(std::int16_t* stereo, std::size_t frames) {
      std::size_t i = 0;
      while (i < frames && offset < clip.size()) {
        for (std::size_t channel = 0; channel < 2; ++channel) {
          const auto index = offset + (channels == 1 ? 0 : channel);
          int sample = clip[index];
          if (phase && index + channels < clip.size()) {
            const int delta = clip[index + channels] - sample;
            sample += static_cast<int>(std::int64_t(delta) * phase / outputRate);
          }
          auto& out = stereo[2 * i + channel];
          out = static_cast<std::int16_t>(std::clamp(out + sample, -32768, 32767));
        }
        ++i;
        if (rate == outputRate) {
          offset += channels;
        } else {
          phase += rate;
          const auto advance = std::min<std::size_t>(phase / outputRate, (clip.size() - offset) / channels);
          offset += advance * channels;
          phase %= outputRate;
        }
      }
      return i;
    }
  };
  std::map<Handle, Source> sources_;
  Handle next_ = 0;
};
}
