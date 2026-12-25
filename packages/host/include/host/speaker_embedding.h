// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
#include "gea_speaker_embedding.hpp"
#include "platform/internal_stack.h"
#endif

namespace gea::host {

// Host facade for TS `SpeakerEmbedding` (core runtime/speaker-embedding.ts).
// On ESP32 builds that enable the speaker-embedding capability, forwards to the
// optional esp-dl speaker-embedding component and supplies the internal-stack
// trampoline required for flash partition MMU map/unmap. On all other targets
// (desktop, web, builds without the capability), compiles to lightweight stubs
// reporting available() == false.
struct SpeakerEmbeddingFacade {
  bool available() const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    return true;
#else
    return false;
#endif
  }

  bool running() const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    return gea_speaker_embedding_running();
#else
    return false;
#endif
  }

  bool start(const std::string &partition, const std::vector<std::uint8_t> &pcm) const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    ensureRunnerRegistered();
    return gea_speaker_embedding_start(partition.c_str(), pcm.data(), pcm.size());
#else
    (void)partition;
    (void)pcm;
    return false;
#endif
  }

  int poll() const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    return gea_speaker_embedding_poll();
#else
    return 0;
#endif
  }

  int embeddingLength() const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    return gea_speaker_embedding_length();
#else
    return 0;
#endif
  }

  double embeddingAt(int index) const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    return static_cast<double>(gea_speaker_embedding_at(index));
#else
    (void)index;
    return 0.0;
#endif
  }

  std::string lastError() const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    return gea_speaker_embedding_last_error();
#else
    return {};
#endif
  }

  double lastLoadMs() const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    return gea_speaker_embedding_last_load_ms();
#else
    return 0.0;
#endif
  }

  double lastPreprocessMs() const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    return gea_speaker_embedding_last_preprocess_ms();
#else
    return 0.0;
#endif
  }

  double lastInferMs() const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    return gea_speaker_embedding_last_infer_ms();
#else
    return 0.0;
#endif
  }

  void unload() const {
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
    ensureRunnerRegistered();
    gea_speaker_embedding_unload();
#endif
  }

 private:
#if defined(ESP_PLATFORM) && defined(GEA_EMBEDDED_SPEAKER_EMBEDDING) && GEA_EMBEDDED_SPEAKER_EMBEDDING
  static bool runOnInternalStack(void (*fn)(void *), void *arg) {
    try {
      gea::platform::onInternalStack([fn, arg]() { fn(arg); }, 4096);
      return true;
    } catch (...) {
      return false;
    }
  }

  static void ensureRunnerRegistered() {
    gea_speaker_embedding_set_internal_stack_runner(&runOnInternalStack);
  }
#endif
};

inline constexpr SpeakerEmbeddingFacade SpeakerEmbedding{};

}  // namespace gea::host
