// SPDX-License-Identifier: Apache-2.0
#include "host/media.h"
#include "audio.h"
#include "host/pcm_stream.h"
#include "host/worker.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <stdexcept>
#include <sys/stat.h>
#include <unordered_map>
#include <utility>
#include <vector>

#include "platform/file_cache.h"
#include "platform/internal_stack.h"

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#endif

#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/types.h>
#endif

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

namespace gea::host {

// Recorded audio waiting for the app. On a chip with PSRAM it lives only there, so capture never
// takes internal or DMA-capable RAM; a chip without PSRAM uses its ordinary heap. A failed
// allocation throws, and the capture path counts the samples it could not keep.
template <typename T>
struct RecorderAllocator {
  using value_type = T;
  RecorderAllocator() = default;
  template <typename U> RecorderAllocator(const RecorderAllocator<U> &) {}
  T *allocate(std::size_t count) {
#ifdef ESP_PLATFORM
    static const bool psram = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
    void *memory = heap_caps_malloc(count * sizeof(T), psram ? MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT : MALLOC_CAP_8BIT);
#else
    void *memory = std::malloc(count * sizeof(T));
#endif
    if (!memory) throw std::bad_alloc();
    return static_cast<T *>(memory);
  }
  void deallocate(T *memory, std::size_t) {
#ifdef ESP_PLATFORM
    heap_caps_free(memory);
#else
    std::free(memory);
#endif
  }
  template <typename U> bool operator==(const RecorderAllocator<U> &) const { return true; }
};

namespace media {
struct RecordedChunk {
  std::vector<std::int16_t, RecorderAllocator<std::int16_t>> pcm;
  // The 44-byte header of a WAV whose length is not known yet, on the first chunk of an audio/wav
  // recording; empty otherwise.
  std::vector<std::uint8_t, RecorderAllocator<std::uint8_t>> header;
  // Samples dropped just before this chunk's first one.
  std::uint64_t droppedBefore = 0;

  std::size_t byteSize() const { return header.size() + pcm.size() * sizeof(std::int16_t); }
  std::vector<std::uint8_t> bytes() const {
    std::vector<std::uint8_t> out(byteSize());
    if (!header.empty()) std::memcpy(out.data(), header.data(), header.size());
    // PCM is little-endian 16-bit, as in the WAV, on every target GeaStack builds for.
    if (!pcm.empty()) std::memcpy(out.data() + header.size(), pcm.data(), pcm.size() * sizeof(std::int16_t));
    return out;
  }
};
}  // namespace media

namespace {

struct PcmCursor {
  std::uint64_t next = 0;
  std::uint64_t dropped = 0;
  std::optional<std::uint64_t> end;
};

using PcmBuffer = std::deque<std::int16_t, pcm::QueueAllocator<std::int16_t>>;

struct TrackState {
  std::string id;
  std::string kind = "audio";
  std::string readyState = "live";
  bool enabled = true;
  PcmBuffer ringBuffer;
  bool capture = true;
  std::uint64_t bufferStart = 0;
  PcmCursor transportCursor;
  bool transportCursorActive = false;
  std::uint64_t nextReader = 1;
  std::unordered_map<std::uint64_t, PcmCursor> readers;
  std::shared_ptr<const media::VideoFrame> videoFrame;
  std::uint64_t videoSequence = 0;
};

void clearTrackPcm(TrackState &track) {
  track.bufferStart += track.ringBuffer.size();
  PcmBuffer().swap(track.ringBuffer);
  track.transportCursor.next = track.bufferStart;
  for (auto &[id, reader] : track.readers) reader.next = track.bufferStart;
}

void trimTrackPcm(TrackState &track) {
  if (!track.transportCursorActive && track.readers.empty()) return;
  auto consumed = track.transportCursorActive ? track.transportCursor.next : track.bufferStart + track.ringBuffer.size();
  for (const auto &[id, reader] : track.readers) consumed = std::min(consumed, reader.next);
  while (!track.ringBuffer.empty() && track.bufferStart < consumed) {
    track.ringBuffer.pop_front();
    ++track.bufferStart;
  }
}

std::size_t readTrackPcm(TrackState &track, PcmCursor &cursor, std::int16_t *samples, std::size_t count) {
  if (!samples || !count) return 0;
  if (cursor.next < track.bufferStart) {
    cursor.dropped += track.bufferStart - cursor.next;
    cursor.next = track.bufferStart;
  }
  const auto offset = static_cast<std::size_t>(cursor.next - track.bufferStart);
  if (cursor.end) {
    if (cursor.next >= *cursor.end) return 0;
    count = std::min(count, static_cast<std::size_t>(*cursor.end - cursor.next));
  }
  const auto copied = std::min(count, track.ringBuffer.size() - offset);
  for (std::size_t i = 0; i < copied; ++i) samples[i] = track.ringBuffer[offset + i];
  cursor.next += copied;
  trimTrackPcm(track);
  return copied;
}

struct StreamState {
  std::string id;
  std::vector<NativeMediaTrackHandle> tracks;
  NativeMediaTrackHandle ownedTrack = 0;
};

using ChunkPtr = std::shared_ptr<media::RecordedChunk>;

struct RecorderState {
  std::string id;
  NativeMediaStreamHandle stream = 0;
  NativeMediaTrackHandle track = 0;
  std::string state = "inactive";
  std::string path;
  std::string mimeType = "audio/wav";
  std::vector<std::int16_t> pcm;
  double sampleRate = gea::platform::audio::deviceSampleRate;
  double channels = 1.0;
  FILE *file = nullptr;
  std::size_t samplesWritten = 0;
  bool writeFailed = false;
  bool defaultPath = false;
  // The context that created the recorder: its handlers run there.
  std::weak_ptr<workers::Context> owner;
  // start(timeslice) without a path: the recording goes to the app in memory, one chunk per timeslice.
  bool chunked = false;
  std::size_t sliceSamples = 0;
  ChunkPtr filling;
  std::deque<ChunkPtr, RecorderAllocator<ChunkPtr>> ready;
  bool headerPending = false;
  // A delivery task is queued on the owner, or running there.
  bool deliveryPosted = false;
  // Stopped by its track or stream ending: the owner fires `stop` after the last chunk.
  bool stopPending = false;
  std::uint64_t droppedPending = 0;
  std::uint64_t droppedTotal = 0;
};

struct RecorderHandlers {
  std::function<void(MediaRecorderDataEvent)> data;
  std::function<void()> stop;
  std::function<void(MediaRecorderErrorEvent)> error;
};

// Handlers hold the app's closures: they are set, called and released on the recorder's owner, and
// destroyed outside this lock.
std::mutex &handlersMutex() {
  static std::mutex m;
  return m;
}

std::unordered_map<NativeMediaRecorderHandle, RecorderHandlers> &handlersTable() {
  static std::unordered_map<NativeMediaRecorderHandle, RecorderHandlers> table;
  return table;
}

void releaseRecorderHandlers(NativeMediaRecorderHandle handle) {
  RecorderHandlers retired;
  {
    std::lock_guard<std::mutex> lock(handlersMutex());
    auto it = handlersTable().find(handle);
    if (it == handlersTable().end()) return;
    retired = std::move(it->second);
    handlersTable().erase(it);
  }
}

std::unordered_map<NativeMediaStreamHandle, StreamState> &streamTable() {
  static std::unordered_map<NativeMediaStreamHandle, StreamState> table;
  return table;
}

std::unordered_map<NativeMediaTrackHandle, TrackState> &trackTable() {
  static std::unordered_map<NativeMediaTrackHandle, TrackState> table;
  return table;
}

std::unordered_map<NativeMediaRecorderHandle, RecorderState> &recorderTable() {
  static std::unordered_map<NativeMediaRecorderHandle, RecorderState> table;
  return table;
}

std::mutex &mediaMutex() {
  static std::mutex m;
  return m;
}

std::atomic<NativeMediaStreamHandle> &nextStreamHandle() {
  static std::atomic<NativeMediaStreamHandle> id{1};
  return id;
}

std::atomic<NativeMediaTrackHandle> &nextTrackHandle() {
  static std::atomic<NativeMediaTrackHandle> id{1};
  return id;
}

std::atomic<NativeMediaRecorderHandle> &nextRecorderHandle() {
  static std::atomic<NativeMediaRecorderHandle> id{1};
  return id;
}

std::string formatHandleId(const char *prefix, std::uint32_t handle) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%s-%u", prefix, static_cast<unsigned>(handle));
  return buf;
}

constexpr std::size_t kCaptureChunkSamples = 2048;
// Eight seconds at the capture driver's configured device rate. Storage grows
// only when a consumer falls behind, using PSRAM instead of I2S DMA memory.
constexpr std::size_t kMaxRingBufferSamples = 8 * gea::platform::audio::deviceSampleRate;
constexpr std::size_t kRecorderFlushSamples = kCaptureChunkSamples;
constexpr unsigned kMaxDefaultRecordingNames = 1000;
constexpr double kDefaultRecorderSampleRate = gea::platform::audio::deviceSampleRate;

#ifdef ESP_PLATFORM
constexpr const char *kMediaLogTag = "gea_media";
#endif

void makeParentDirs(const std::string &path) {
  std::size_t pos = 1;
  while ((pos = path.find('/', pos)) != std::string::npos) {
    const std::string dir = path.substr(0, pos);
    if (!dir.empty()) {
#if defined(_WIN32)
      _mkdir(dir.c_str());
#else
      mkdir(dir.c_str(), 0775);
#endif
    }
    ++pos;
  }
}

void writeLe16(FILE *file, std::uint16_t value) {
  std::uint8_t bytes[2] = {
      static_cast<std::uint8_t>(value & 0xffu),
      static_cast<std::uint8_t>((value >> 8) & 0xffu),
  };
  std::fwrite(bytes, 1, sizeof(bytes), file);
}

void writeLe32(FILE *file, std::uint32_t value) {
  std::uint8_t bytes[4] = {
      static_cast<std::uint8_t>(value & 0xffu),
      static_cast<std::uint8_t>((value >> 8) & 0xffu),
      static_cast<std::uint8_t>((value >> 16) & 0xffu),
      static_cast<std::uint8_t>((value >> 24) & 0xffu),
  };
  std::fwrite(bytes, 1, sizeof(bytes), file);
}

std::uint32_t wavDataBytesForSamples(std::size_t sampleCount) {
  const auto bytes = sampleCount * sizeof(std::int16_t);
  return static_cast<std::uint32_t>(bytes);
}

void writeWavHeader(FILE *file, std::uint32_t dataBytes, int sampleRate, int channels) {
  const std::uint32_t riffBytes = 36u + dataBytes;
  const std::uint16_t channelCount = static_cast<std::uint16_t>(channels <= 0 ? 1 : channels);
  const std::uint32_t rate = static_cast<std::uint32_t>(sampleRate <= 0 ? kDefaultRecorderSampleRate : sampleRate);
  const std::uint16_t bitsPerSample = 16;
  const std::uint16_t blockAlign = static_cast<std::uint16_t>(channelCount * (bitsPerSample / 8));
  const std::uint32_t byteRate = rate * blockAlign;

  std::fwrite("RIFF", 1, 4, file);
  writeLe32(file, riffBytes);
  std::fwrite("WAVE", 1, 4, file);
  std::fwrite("fmt ", 1, 4, file);
  writeLe32(file, 16);
  writeLe16(file, 1);
  writeLe16(file, channelCount);
  writeLe32(file, rate);
  writeLe32(file, byteRate);
  writeLe16(file, blockAlign);
  writeLe16(file, bitsPerSample);
  std::fwrite("data", 1, 4, file);
  writeLe32(file, dataBytes);
}

bool patchWavHeader(FILE *file, std::uint32_t dataBytes) {
  if (!file) return false;
  if (std::fflush(file) != 0) return false;
  const std::uint32_t riffBytes = 36u + dataBytes;
  if (std::fseek(file, 4, SEEK_SET) != 0) return false;
  writeLe32(file, riffBytes);
  if (std::fseek(file, 40, SEEK_SET) != 0) return false;
  writeLe32(file, dataBytes);
  return std::fflush(file) == 0;
}

double writeWavFileOnInternalStack(const std::string &path, const std::vector<std::int16_t> &samples, int sampleRate, int channels) {
  if (path.empty()) return 0.0;
  gea::platform::storage::ensureMounted();
  const std::string host = gea::platform::storage::hostPath(path);
  makeParentDirs(host);

  FILE *file = std::fopen(host.c_str(), "wb");
  if (!file) {
#ifdef ESP_PLATFORM
    ESP_LOGE(kMediaLogTag, "failed to open WAV for write path=%s errno=%d", path.c_str(), errno);
#endif
    return 0.0;
  }

  const std::uint32_t dataBytes = wavDataBytesForSamples(samples.size());
  writeWavHeader(file, dataBytes, sampleRate, channels);
  std::size_t writtenSamples = 0;
  while (writtenSamples < samples.size()) {
    const std::size_t remaining = samples.size() - writtenSamples;
    const std::size_t chunkSamples = std::min<std::size_t>(remaining, 2048);
    const std::size_t written = std::fwrite(samples.data() + writtenSamples, sizeof(std::int16_t), chunkSamples, file);
    writtenSamples += written;
    if (written != chunkSamples) break;
  }
  const std::uint32_t actualDataBytes = static_cast<std::uint32_t>(writtenSamples * sizeof(std::int16_t));
  if (actualDataBytes != dataBytes) {
    patchWavHeader(file, actualDataBytes);
#ifdef ESP_PLATFORM
    ESP_LOGW(kMediaLogTag,
             "partial WAV write path=%s samples=%u/%u errno=%d",
             path.c_str(),
             static_cast<unsigned>(writtenSamples),
             static_cast<unsigned>(samples.size()),
             errno);
#endif
  }
  const bool ok = std::fclose(file) == 0;
  if (!ok) {
#ifdef ESP_PLATFORM
    ESP_LOGE(kMediaLogTag, "failed to close WAV path=%s errno=%d", path.c_str(), errno);
#endif
    return 0.0;
  }
  return static_cast<double>(44u + actualDataBytes);
}

double writeWavFile(const std::string &path, const std::vector<std::int16_t> &samples, int sampleRate, int channels) {
  double result{};
  gea::platform::onInternalStack([&] { result = writeWavFileOnInternalStack(path, samples, sampleRate, channels); });
  return result;
}


bool recordingPathAssigned(const std::string &path) {
  for (const auto &entry : recorderTable()) {
    if (entry.second.path == path) return true;
  }
  return false;
}

// Recorder handles restart at 1 on every boot, so a name derived from the handle alone would overwrite
// a recording left from before the reboot. Picks the first name no recorder holds and that is definitely
// absent from the card; empty when there is none, so recording fails instead of overwriting.
// Call with mediaMutex() held, so two recorders cannot pick the same name.
std::string nextDefaultRecordingPath(NativeMediaRecorderHandle handle) {
  gea::platform::storage::ensureMounted();
  char buf[96];
  const auto first = static_cast<unsigned>(handle);
  for (unsigned number = first; number < first + kMaxDefaultRecordingNames; ++number) {
    std::snprintf(buf, sizeof(buf), "/sdcard/recordings/recording_%03u.wav", number);
    if (recordingPathAssigned(buf)) continue;

    struct stat info;
    if (stat(gea::platform::storage::hostPath(buf).c_str(), &info) != 0 && errno == ENOENT) return buf;
  }
  return {};
}

// A default name is claimed by creating the file ("x" fails if it exists), so it never replaces a file that
// appeared after the name was picked, or this recorder's previous recording; it moves on to the next name.
std::FILE *openRecorderOutput(RecorderState &recorder, NativeMediaRecorderHandle handle) {
  if (!recorder.defaultPath) return std::fopen(gea::platform::storage::hostPath(recorder.path).c_str(), "wb");

  for (;;) {
    std::FILE *file = std::fopen(gea::platform::storage::hostPath(recorder.path).c_str(), "wbx");
    if (file || errno != EEXIST) return file;

    recorder.path = nextDefaultRecordingPath(handle);
    if (recorder.path.empty()) return nullptr;
  }
}

bool openRecorderFileOnInternalStack(RecorderState &recorder, NativeMediaRecorderHandle handle) {
  if (recorder.path.empty()) return false;
  gea::platform::storage::ensureMounted();
  makeParentDirs(gea::platform::storage::hostPath(recorder.path));
  recorder.file = openRecorderOutput(recorder, handle);
  recorder.samplesWritten = 0;
  recorder.writeFailed = false;
  if (!recorder.file) {
    recorder.writeFailed = true;
#ifdef ESP_PLATFORM
    ESP_LOGE(kMediaLogTag, "failed to open recorder WAV path=%s errno=%d", recorder.path.c_str(), errno);
#endif
    return false;
  }
  writeWavHeader(recorder.file, 0, static_cast<int>(recorder.sampleRate), static_cast<int>(recorder.channels));
  return true;
}

bool openRecorderFile(RecorderState &recorder, NativeMediaRecorderHandle handle) {
  bool result{};
  gea::platform::onInternalStack([&] { result = openRecorderFileOnInternalStack(recorder, handle); });
  return result;
}


void closeRecorderFileOnInternalStack(RecorderState &recorder) {
  if (!recorder.file) return;
  std::fclose(recorder.file);
  recorder.file = nullptr;
}

void closeRecorderFile(RecorderState &recorder) {
  gea::platform::onInternalStack([&] { closeRecorderFileOnInternalStack(recorder); });
}


bool flushRecorderPcmOnInternalStack(RecorderState &recorder) {
  if (!recorder.file || recorder.pcm.empty() || recorder.writeFailed) return !recorder.writeFailed;
  std::size_t writtenSamples = 0;
  while (writtenSamples < recorder.pcm.size()) {
    const std::size_t remaining = recorder.pcm.size() - writtenSamples;
    const std::size_t chunkSamples = std::min<std::size_t>(remaining, 2048);
    const std::size_t written =
        std::fwrite(recorder.pcm.data() + writtenSamples, sizeof(std::int16_t), chunkSamples, recorder.file);
    recorder.samplesWritten += written;
    writtenSamples += written;
    if (written != chunkSamples) {
      recorder.writeFailed = true;
#ifdef ESP_PLATFORM
      ESP_LOGW(kMediaLogTag,
               "recorder WAV write stopped path=%s samples=%u errno=%d",
               recorder.path.c_str(),
               static_cast<unsigned>(recorder.samplesWritten),
               errno);
#endif
      recorder.pcm.clear();
      return false;
    }
  }
  recorder.pcm.clear();
  return true;
}

bool flushRecorderPcm(RecorderState &recorder) {
  bool result{};
  gea::platform::onInternalStack([&] { result = flushRecorderPcmOnInternalStack(recorder); });
  return result;
}


void appendRecorderPcm(RecorderState &recorder, const std::int16_t *samples, std::size_t count) {
  if (!recorder.file || recorder.writeFailed || !samples || count == 0) return;
  recorder.pcm.insert(recorder.pcm.end(), samples, samples + count);
  if (recorder.pcm.size() >= kRecorderFlushSamples) flushRecorderPcm(recorder);
}

double finalizeRecorderFileOnInternalStack(RecorderState &recorder) {
  flushRecorderPcm(recorder);
  std::vector<std::int16_t>().swap(recorder.pcm);  // the entry outlives the recording; free its staging
  if (!recorder.file) return 0.0;
  const auto dataBytes = wavDataBytesForSamples(recorder.samplesWritten);
  const bool patched = patchWavHeader(recorder.file, dataBytes);
  const bool closed = std::fclose(recorder.file) == 0;
  recorder.file = nullptr;
  if (!patched || !closed) {
    recorder.writeFailed = true;
#ifdef ESP_PLATFORM
    ESP_LOGE(kMediaLogTag,
             "failed to finalize recorder WAV path=%s patched=%d closed=%d errno=%d",
             recorder.path.c_str(),
             patched ? 1 : 0,
             closed ? 1 : 0,
             errno);
#endif
    return 0.0;
  }
  return static_cast<double>(44u + dataBytes);
}

double finalizeRecorderFile(RecorderState &recorder) {
  double result{};
  gea::platform::onInternalStack([&] { result = finalizeRecorderFileOnInternalStack(recorder); });
  return result;
}


std::vector<std::uint8_t> readFileBytesOnInternalStack(const std::string &path) {
  if (path.empty()) return {};
  gea::platform::storage::ensureMounted();
  FILE *file = std::fopen(gea::platform::storage::hostPath(path).c_str(), "rb");
  if (!file) return {};
  std::fseek(file, 0, SEEK_END);
  const long size = std::ftell(file);
  if (size <= 0) {
    std::fclose(file);
    return {};
  }
  std::fseek(file, 0, SEEK_SET);
  std::vector<std::uint8_t> out(static_cast<std::size_t>(size));
  const std::size_t read = std::fread(out.data(), 1, out.size(), file);
  std::fclose(file);
  out.resize(read);
  return out;
}

std::vector<std::uint8_t> readFileBytes(const std::string &path) {
  std::vector<std::uint8_t> result{};
  gea::platform::onInternalStack([&] { result = readFileBytesOnInternalStack(path); });
  return result;
}

// --- Recording in memory: start(timeslice) without a path -------------------------------------------
//
// The capture task only copies samples into PSRAM chunks under the media lock and, when a chunk fills,
// queues one delivery on the recorder's owner. It never waits on the app. The owner hands the chunks to
// `ondataavailable` one per task, in order. When the app falls behind and the backlog reaches
// kRecorderBacklogBytes, the full chunk waits and new samples are dropped and counted; the count goes to
// `onerror` just before the chunk that follows the gap.

// Audio shorter than this per timeslice would only add tasks: one capture frame on a board is 20 ms.
constexpr double kMinRecorderTimesliceMs = 20.0;

bool isWavMimeType(const std::string &mimeType) {
  return mimeType.empty() || mimeType == "audio/wav" || mimeType == "audio/wave" || mimeType == "audio/x-wav" ||
         mimeType.rfind("audio/wav;", 0) == 0;
}

void putLe16(std::uint8_t *out, std::uint16_t value) {
  out[0] = static_cast<std::uint8_t>(value & 0xffu);
  out[1] = static_cast<std::uint8_t>((value >> 8) & 0xffu);
}

void putLe32(std::uint8_t *out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) out[i] = static_cast<std::uint8_t>((value >> (8 * i)) & 0xffu);
}

// A 16-bit PCM WAV header whose RIFF and data sizes say "unknown length" (0xFFFFFFFF), as a recording
// streamed while it is made carries.
void streamingWavHeader(std::uint8_t *out, int sampleRate, int channels) {
  const std::uint16_t channelCount = static_cast<std::uint16_t>(channels <= 0 ? 1 : channels);
  const std::uint32_t rate = static_cast<std::uint32_t>(sampleRate <= 0 ? kDefaultRecorderSampleRate : sampleRate);
  const std::uint16_t blockAlign = static_cast<std::uint16_t>(channelCount * 2);
  std::memcpy(out, "RIFF", 4);
  putLe32(out + 4, 0xffffffffu);
  std::memcpy(out + 8, "WAVE", 4);
  std::memcpy(out + 12, "fmt ", 4);
  putLe32(out + 16, 16);
  putLe16(out + 20, 1);
  putLe16(out + 22, channelCount);
  putLe32(out + 24, rate);
  putLe32(out + 28, rate * blockAlign);
  putLe16(out + 32, blockAlign);
  putLe16(out + 34, 16);
  std::memcpy(out + 36, "data", 4);
  putLe32(out + 40, 0xffffffffu);
}

std::size_t maxReadyChunks(const RecorderState &recorder) {
  const auto sliceBytes = recorder.sliceSamples * sizeof(std::int16_t);
  // The chunk being filled counts too; at least one more may wait.
  return std::max<std::size_t>(1, media::kRecorderBacklogBytes / sliceBytes - 1);
}

// A new, empty chunk, with room for a whole timeslice unless it is an empty last one; null when
// memory ran out.
ChunkPtr newRecorderChunk(RecorderState &recorder, bool forSamples = true) {
  try {
    auto chunk = std::allocate_shared<media::RecordedChunk>(RecorderAllocator<media::RecordedChunk>{});
    if (forSamples) chunk->pcm.reserve(recorder.sliceSamples);
    if (recorder.headerPending) {
      chunk->header.resize(44);
      streamingWavHeader(chunk->header.data(), static_cast<int>(recorder.sampleRate), static_cast<int>(recorder.channels));
      recorder.headerPending = false;
    }
    return chunk;
  } catch (const std::bad_alloc &) {
    return nullptr;
  }
}

void deliverRecorderChunk(NativeMediaRecorderHandle handle);

// Queues one delivery on the owner unless one is already queued. Called with mediaMutex() held; the
// owner's queue takes its own lock and never calls back into media.
void postRecorderDelivery(NativeMediaRecorderHandle handle, RecorderState &recorder) {
  if (recorder.deliveryPosted) return;
  const auto owner = recorder.owner.lock();
  if (!owner || owner->stopped()) return;
  recorder.deliveryPosted = owner->post([handle] { deliverRecorderChunk(handle); });
}

void dropRecorderSamples(RecorderState &recorder, std::size_t count) {
  recorder.droppedPending += count;
  recorder.droppedTotal += count;
}

// The capture side, under mediaMutex(): copy, and queue a chunk the moment it is full.
void appendRecorderChunks(NativeMediaRecorderHandle handle, RecorderState &recorder, const std::int16_t *samples,
                          std::size_t count) {
  while (count) {
    if (recorder.filling && recorder.filling->pcm.size() >= recorder.sliceSamples) {
      if (recorder.ready.size() >= maxReadyChunks(recorder)) {
        dropRecorderSamples(recorder, count);
        return;
      }
      try {
        recorder.ready.push_back(std::move(recorder.filling));
      } catch (const std::bad_alloc &) {
        dropRecorderSamples(recorder, count);
        return;
      }
      postRecorderDelivery(handle, recorder);
    }
    if (!recorder.filling) {
      recorder.filling = newRecorderChunk(recorder);
      if (!recorder.filling) {
        dropRecorderSamples(recorder, count);
        return;
      }
      recorder.filling->droppedBefore = recorder.droppedPending;
      recorder.droppedPending = 0;
    }
    auto &pcm = recorder.filling->pcm;
    const auto take = std::min(count, recorder.sliceSamples - pcm.size());
    pcm.insert(pcm.end(), samples, samples + take);
    samples += take;
    count -= take;
  }
  // A chunk that just filled goes now, not with the next frame.
  if (recorder.filling && recorder.filling->pcm.size() >= recorder.sliceSamples &&
      recorder.ready.size() < maxReadyChunks(recorder)) {
    try {
      recorder.ready.push_back(std::move(recorder.filling));
      postRecorderDelivery(handle, recorder);
    } catch (const std::bad_alloc &) {
    }
  }
}

// Ends an in-memory recording under mediaMutex(): what was filling becomes the last chunk. With nothing
// filling, or samples dropped after it, an empty last chunk follows (as a browser's last
// `dataavailable` can be empty), and carries the drop.
void endChunkedRecorderLocked(RecorderState &recorder) {
  recorder.state = "inactive";
  try {
    const bool filled = static_cast<bool>(recorder.filling);
    if (filled) recorder.ready.push_back(std::move(recorder.filling));
    if (!filled || recorder.droppedPending) {
      auto tail = newRecorderChunk(recorder, false);
      if (tail) {
        tail->droppedBefore = recorder.droppedPending;
        recorder.droppedPending = 0;
        recorder.ready.push_back(std::move(tail));
      }
    }
  } catch (const std::bad_alloc &) {
  }
}

struct RecorderDelivery {
  GeaAudioBlob blob;
  std::uint64_t droppedBefore = 0;
};

RecorderDelivery recorderDelivery(const RecorderState &recorder, ChunkPtr chunk) {
  RecorderDelivery delivery;
  delivery.droppedBefore = chunk->droppedBefore;
  delivery.blob.type = recorder.mimeType.empty() ? std::string("audio/wav") : recorder.mimeType;
  delivery.blob.size = static_cast<double>(chunk->byteSize());
  delivery.blob.chunk = std::move(chunk);
  return delivery;
}

// On the owner: `error` for a gap just before this chunk, then `dataavailable`.
void dispatchRecorderDelivery(NativeMediaRecorderHandle handle, const RecorderDelivery &delivery) {
  if (delivery.droppedBefore) {
#ifdef ESP_PLATFORM
    ESP_LOGW(kMediaLogTag, "recorder %u dropped %llu samples: the app fell behind", static_cast<unsigned>(handle),
             static_cast<unsigned long long>(delivery.droppedBefore));
#endif
    std::function<void(MediaRecorderErrorEvent)> error;
    media::get_recorder_handler(handle, error);
    if (error) {
      error(MediaRecorderErrorEvent{
          "MediaRecorder dropped " + std::to_string(delivery.droppedBefore) +
              " samples: the app took the recorded audio more slowly than it was recorded",
          static_cast<double>(delivery.droppedBefore)});
    }
  }
  std::function<void(MediaRecorderDataEvent)> data;
  media::get_recorder_handler(handle, data);
  if (data) data(MediaRecorderDataEvent{delivery.blob});
}

void fireRecorderStop(NativeMediaRecorderHandle handle) {
  std::function<void()> stop;
  media::get_recorder_handler(handle, stop);
  if (stop) stop();
}

// A recorder that is not recording, has handed over everything, and whose track has ended can never
// fire again. Called with mediaMutex() held.
bool recorderFinishedLocked(const RecorderState &recorder) {
  if (recorder.state == "recording" || recorder.deliveryPosted || recorder.stopPending || !recorder.ready.empty())
    return false;
  const auto track = trackTable().find(recorder.track);
  return track == trackTable().end() || track->second.readyState == "ended";
}

// On the owner: a finished recorder's handlers, the app's closures, are released, so they stop keeping
// what they capture alive. The recorder itself still answers `state` and `droppedSamples`.
void releaseFinishedRecorder(NativeMediaRecorderHandle handle) {
  {
    std::lock_guard<std::mutex> lock(mediaMutex());
    auto it = recorderTable().find(handle);
    if (it == recorderTable().end() || !recorderFinishedLocked(it->second)) return;
  }
  releaseRecorderHandlers(handle);
}

// Under mediaMutex(), when a track ends under a recorder that has stopped: the check runs on its owner.
void postFinishedRecorderCheckLocked(NativeMediaRecorderHandle handle, const RecorderState &recorder) {
  if (recorder.state == "recording" || recorder.stopPending) return;  // the last delivery checks
  const auto owner = recorder.owner.lock();
  if (owner && !owner->stopped()) owner->post([handle] { releaseFinishedRecorder(handle); });
}

// The owner's delivery task: one chunk, then the next as a task of its own, so a backlog shares the
// thread with everything else on it.
void deliverRecorderChunk(NativeMediaRecorderHandle handle) {
  RecorderDelivery delivery;
  bool deliver = false;
  bool more = false;
  bool stopNow = false;
  std::shared_ptr<workers::Context> owner;
  {
    std::lock_guard<std::mutex> lock(mediaMutex());
    auto it = recorderTable().find(handle);
    if (it == recorderTable().end()) return;
    auto &recorder = it->second;
    if (!recorder.ready.empty()) {
      delivery = recorderDelivery(recorder, std::move(recorder.ready.front()));
      recorder.ready.pop_front();
      deliver = true;
    }
    more = !recorder.ready.empty();
    if (!more && recorder.stopPending) {
      recorder.stopPending = false;
      stopNow = true;
    }
    if (more) owner = recorder.owner.lock();
    else recorder.deliveryPosted = false;
  }
  if (deliver) dispatchRecorderDelivery(handle, delivery);
  if (stopNow) fireRecorderStop(handle);
  if (more) {
    const bool posted = owner && !owner->stopped() && owner->post([handle] { deliverRecorderChunk(handle); });
    if (!posted) {
      std::lock_guard<std::mutex> lock(mediaMutex());
      auto it = recorderTable().find(handle);
      if (it != recorderTable().end()) it->second.deliveryPosted = false;
    }
  } else {
    releaseFinishedRecorder(handle);
  }
}

// A track or stream ended under a recording in memory: the owner gets the rest and `stop`.
void endChunkedRecorderFromCaptureLocked(NativeMediaRecorderHandle handle, RecorderState &recorder) {
  endChunkedRecorderLocked(recorder);
  recorder.stopPending = true;
  postRecorderDelivery(handle, recorder);
}

void clearChunkedRecorderLocked(RecorderState &recorder) {
  recorder.filling.reset();
  recorder.ready.clear();
  recorder.stopPending = false;
}

}  // namespace

namespace media {

#ifdef ESP_PLATFORM
void platform_attach_track(NativeMediaTrackHandle handle);
void platform_detach_track(NativeMediaTrackHandle handle);
#else
__attribute__((weak)) void platform_attach_track(NativeMediaTrackHandle) {}
__attribute__((weak)) void platform_detach_track(NativeMediaTrackHandle) {}
#endif

NativeMediaStreamHandle create_audio_stream(bool capture) {
  auto streamHandle = nextStreamHandle()++;
  auto trackHandle = nextTrackHandle()++;
  {
    std::lock_guard<std::mutex> lock(mediaMutex());
    trackTable()[trackHandle] = TrackState{
        formatHandleId("track", trackHandle), "audio", "live", true, {}, capture};
    streamTable()[streamHandle] = StreamState{
        formatHandleId("stream", streamHandle), {trackHandle}, trackHandle};
  }
  if (capture) platform_attach_track(trackHandle);
  return streamHandle;
}
NativeMediaStreamHandle create_stream() { return create_audio_stream(true); }
NativeMediaStreamHandle create_remote_stream() { return create_audio_stream(false); }

NativeMediaStreamHandle create_remote_video_stream() {
  const auto streamHandle = nextStreamHandle()++;
  const auto trackHandle = nextTrackHandle()++;
  std::lock_guard<std::mutex> lock(mediaMutex());
  trackTable()[trackHandle] = TrackState{
      formatHandleId("track", trackHandle), "video", "live", true, {}, false};
  streamTable()[streamHandle] = StreamState{
      formatHandleId("stream", streamHandle), {trackHandle}, trackHandle};
  return streamHandle;
}

bool publish_video_frame(NativeMediaTrackHandle handle, std::shared_ptr<VideoFrame> frame) {
  if (!frame || !frame->width || !frame->height || frame->width > 1920 || frame->height > 1080 ||
      frame->rgb565.size() != std::size_t(frame->width) * frame->height) return false;
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(handle);
  if (it == trackTable().end() || it->second.kind != "video" ||
      !it->second.enabled || it->second.readyState != "live") return false;
  frame->sequence = ++it->second.videoSequence;
  it->second.videoFrame = std::move(frame);
  return true;
}

std::shared_ptr<const VideoFrame> latest_video_frame(NativeMediaTrackHandle handle) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(handle);
  return it == trackTable().end() ? nullptr : it->second.videoFrame;
}

NativeMediaStreamHandle create_stream_from_tracks(const std::vector<MediaStreamTrack> &tracks) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  std::vector<NativeMediaTrackHandle> members;
  for (const auto &track : tracks) {
    if (trackTable().find(track.nativeHandle) == trackTable().end())
      throw std::invalid_argument("MediaStream requires valid media tracks");
    if (std::find(members.begin(), members.end(), track.nativeHandle) == members.end())
      members.push_back(track.nativeHandle);
  }
  const auto handle = nextStreamHandle()++;
  streamTable()[handle] = StreamState{formatHandleId("stream", handle), std::move(members), 0};
  return handle;
}

NativeMediaTrackHandle stream_audio_track(NativeMediaStreamHandle handle) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = streamTable().find(handle);
  if (it == streamTable().end()) return 0;
  for (auto handle : it->second.tracks) {
    const auto track = trackTable().find(handle);
    if (track != trackTable().end() && track->second.kind == "audio") return handle;
  }
  return 0;
}

void destroy_stream(NativeMediaStreamHandle handle) {
  NativeMediaTrackHandle trackHandle = 0;
  bool capture = false;
  {
    std::lock_guard<std::mutex> lock(mediaMutex());
    auto it = streamTable().find(handle);
    if (it == streamTable().end()) return;
    trackHandle = it->second.ownedTrack;
    auto track = trackTable().find(trackHandle);
    capture = track != trackTable().end() && track->second.capture && track->second.enabled && track->second.readyState != "ended";
    for (auto &entry : recorderTable()) {
      if (entry.second.track != trackHandle) continue;
      if (entry.second.state == "recording") {
        if (entry.second.chunked) {
          endChunkedRecorderFromCaptureLocked(entry.first, entry.second);
          continue;
        }
        finalizeRecorderFile(entry.second);
        entry.second.state = "inactive";
      }
      postFinishedRecorderCheckLocked(entry.first, entry.second);
    }
    // Destroying a container must not destroy tracks shared with another
    // stream. The transport/capture owner ends its source, retaining ended
    // track identity while another container still names it.
    if (track != trackTable().end()) {
      track->second.readyState = "ended";
      clearTrackPcm(track->second);
      track->second.videoFrame.reset();
      const bool shared = std::any_of(streamTable().begin(), streamTable().end(), [&](const auto &entry) {
        return entry.first != handle && std::find(entry.second.tracks.begin(), entry.second.tracks.end(), trackHandle) != entry.second.tracks.end();
      });
      if (!shared) trackTable().erase(track);
    }
    streamTable().erase(it);
  }
  if (trackHandle && capture) platform_detach_track(trackHandle);
}

// A program switch ends every stream, track and recorder: they belong to the
// program going out, and nothing else would stop its capture or free their PCM
// buffers (a ring buffer is up to 64 KB) until the next reboot. Handles are
// never reused, so a stale handle the program's teardown still holds finds
// nothing and does nothing.
void release_all() {
  std::vector<NativeMediaTrackHandle> detach;
  std::vector<NativeMediaRecorderHandle> released;
  {
    std::lock_guard<std::mutex> lock(mediaMutex());
    for (auto &entry : recorderTable()) {
      if (entry.second.state == "recording" && !entry.second.chunked) finalizeRecorderFile(entry.second);
      closeRecorderFile(entry.second);
      clearChunkedRecorderLocked(entry.second);
      // A Worker's recorder is released on that Worker, by its own cleanup.
      const auto owner = entry.second.owner.lock();
      if (owner && owner->isMain()) released.push_back(entry.first);
    }
    for (const auto &entry : trackTable()) {
      const auto &track = entry.second;
      if (track.capture && track.enabled && track.readyState != "ended") detach.push_back(entry.first);
    }
    recorderTable().clear();
    trackTable().clear();
    streamTable().clear();
  }
  // Outside the media lock: the capture task injects PCM under that lock.
  for (auto handle : detach) platform_detach_track(handle);
  // The departing program's handlers, outside the media lock: releasing a closure can call back in.
  for (auto handle : released) releaseRecorderHandlers(handle);
}

void track_inject_pcm(NativeMediaTrackHandle handle, const std::int16_t *samples, std::size_t count) {
  if (!samples || !count) return;
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(handle);
  if (!samples || it == trackTable().end() || it->second.kind != "audio" || !it->second.enabled || it->second.readyState == "ended") return;
  auto &buffer = it->second.ringBuffer;
  for (std::size_t i = 0; i < count; ++i) {
    if (buffer.size() >= kMaxRingBufferSamples) {
      buffer.pop_front();
      ++it->second.bufferStart;
    }
    buffer.push_back(samples[i]);
  }
  for (auto &entry : recorderTable()) {
    auto &recorder = entry.second;
    if (recorder.track == handle && recorder.state == "recording") {
      if (recorder.chunked) appendRecorderChunks(entry.first, recorder, samples, count);
      else appendRecorderPcm(recorder, samples, count);
    }
  }
}

std::size_t track_read_pcm(NativeMediaTrackHandle handle, std::int16_t *samples, std::size_t max_samples) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(handle);
  if (it == trackTable().end()) return 0;
  if (!it->second.transportCursorActive) {
    it->second.transportCursorActive = true;
    it->second.transportCursor.next = it->second.bufferStart;
  }
  return readTrackPcm(it->second, it->second.transportCursor, samples, max_samples);
}

TrackPcmReader::TrackPcmReader(NativeMediaTrackHandle track, bool includeBuffered) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(track);
  if (it == trackTable().end() || it->second.readyState == "ended") return;
  track_ = track;
  reader_ = it->second.nextReader++;
  it->second.readers.emplace(reader_, PcmCursor{it->second.bufferStart + (includeBuffered ? 0 : it->second.ringBuffer.size()), 0});
  trimTrackPcm(it->second);
}

TrackPcmReader::~TrackPcmReader() { release(); }

TrackPcmReader::TrackPcmReader(TrackPcmReader &&other) noexcept
    : track_(std::exchange(other.track_, 0)), reader_(std::exchange(other.reader_, 0)) {}

TrackPcmReader &TrackPcmReader::operator=(TrackPcmReader &&other) noexcept {
  if (this != &other) {
    release();
    track_ = std::exchange(other.track_, 0);
    reader_ = std::exchange(other.reader_, 0);
  }
  return *this;
}

void TrackPcmReader::release() {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(track_);
  if (it != trackTable().end()) {
    it->second.readers.erase(reader_);
    trimTrackPcm(it->second);
  }
  track_ = 0;
  reader_ = 0;
}

std::size_t TrackPcmReader::read(std::int16_t *samples, std::size_t count) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(track_);
  if (it == trackTable().end()) return 0;
  auto cursor = it->second.readers.find(reader_);
  if (cursor == it->second.readers.end()) return 0;
  return readTrackPcm(it->second, cursor->second, samples, count);
}

std::uint64_t TrackPcmReader::droppedSamples() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = trackTable().find(track_);
  if (it == trackTable().end()) return 0;
  const auto cursor = it->second.readers.find(reader_);
  if (cursor == it->second.readers.end()) return 0;
  return cursor->second.dropped + (cursor->second.next < it->second.bufferStart ? it->second.bufferStart - cursor->second.next : 0);
}

std::size_t TrackPcmReader::pendingSamples() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = trackTable().find(track_);
  if (it == trackTable().end()) return 0;
  const auto cursor = it->second.readers.find(reader_);
  if (cursor == it->second.readers.end()) return 0;
  auto end = it->second.bufferStart + it->second.ringBuffer.size();
  if (cursor->second.end) end = std::min(end, *cursor->second.end);
  const auto next = std::max(cursor->second.next, it->second.bufferStart);
  return end > next ? end - next : 0;
}

void TrackPcmReader::discardBuffered() {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = trackTable().find(track_);
  if (it == trackTable().end()) return;
  const auto cursor = it->second.readers.find(reader_);
  if (cursor == it->second.readers.end()) return;
  cursor->second.next = it->second.bufferStart + it->second.ringBuffer.size();
  cursor->second.end.reset();
  trimTrackPcm(it->second);
}

void TrackPcmReader::beginDrain() {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = trackTable().find(track_);
  if (it == trackTable().end()) return;
  const auto cursor = it->second.readers.find(reader_);
  if (cursor == it->second.readers.end() || cursor->second.end) return;
  // Snapshot once: an RTP track keeps delivering silence between replies.
  cursor->second.end = it->second.bufferStart + it->second.ringBuffer.size();
}

namespace {
std::mutex &inputDeviceMutex() {
  static std::mutex mutex;
  return mutex;
}

std::string &inputDevice() {
  static std::string device;
  return device;
}

int &inputChannel() {
  static int channel = -1;
  return channel;
}
}  // namespace

#ifndef ESP_PLATFORM
__attribute__((weak)) std::vector<MediaDeviceInfo> platform_input_devices() { return {}; }
__attribute__((weak)) void platform_input_device_changed() {}
#else
std::vector<MediaDeviceInfo> platform_input_devices() { return {}; }
void platform_input_device_changed() {}
#endif

std::vector<MediaDeviceInfo> enumerate_devices() {
  auto inputs = platform_input_devices();
  if (inputs.empty()) return inputs;
  std::vector<MediaDeviceInfo> out;
  out.reserve(inputs.size() + 1);
  // As in a browser, the system default comes first under its own id; its label names the device it is now.
  out.push_back(MediaDeviceInfo{"default", "audioinput", inputs.front().label, inputs.front().groupId,
                                inputs.front().channelCount});
  for (auto &input : inputs) out.push_back(std::move(input));
  return out;
}

std::string requested_input_device() {
  std::lock_guard<std::mutex> lock(inputDeviceMutex());
  return inputDevice();
}

int requested_input_channel() {
  std::lock_guard<std::mutex> lock(inputDeviceMutex());
  return inputChannel();
}

NativeMediaStreamHandle get_user_media_audio(const std::string &deviceId) { return get_user_media_audio(deviceId, -1); }

NativeMediaStreamHandle get_user_media_audio(const std::string &deviceId, int channel) {
  const std::string next = deviceId == "default" ? std::string() : deviceId;
  const int nextChannel = channel < 0 ? -1 : channel;
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(inputDeviceMutex());
    changed = inputDevice() != next || inputChannel() != nextChannel;
    inputDevice() = next;
    inputChannel() = nextChannel;
  }
  if (changed) platform_input_device_changed();
  return get_user_media_audio();
}

NativeMediaStreamHandle get_user_media_audio() {
  const auto handle = create_stream();
  const auto owner = workers::Context::current();
  if (!owner->isMain()) {
    try {
      owner->addCleanup([handle] { destroy_stream(handle); });
    } catch (...) {
      destroy_stream(handle);
      throw;
    }
  }
  return handle;
}

// A Worker's recorder ends with the Worker, on its task: a recording is closed and its handlers, the
// Worker's closures, are released there.
void release_recorder(NativeMediaRecorderHandle handle) {
  {
    std::lock_guard<std::mutex> lock(mediaMutex());
    auto it = recorderTable().find(handle);
    if (it != recorderTable().end()) {
      if (it->second.state == "recording" && !it->second.chunked) finalizeRecorderFile(it->second);
      closeRecorderFile(it->second);
      clearChunkedRecorderLocked(it->second);
      recorderTable().erase(it);
    }
  }
  releaseRecorderHandlers(handle);
}

NativeMediaRecorderHandle create_recorder(NativeMediaStreamHandle stream, const std::string &path, const std::string &mimeType) {
  const auto recorderHandle = nextRecorderHandle()++;
  const auto trackHandle = stream_audio_track(stream);
  const auto owner = workers::Context::current();
  {
    std::lock_guard<std::mutex> lock(mediaMutex());
    // Without a path the file name is picked at start(), and only when the recording goes to a file.
    recorderTable()[recorderHandle] = RecorderState{
        formatHandleId("recorder", recorderHandle),
        stream,
        trackHandle,
        "inactive",
        path,
        mimeType.empty() ? std::string("audio/wav") : mimeType,
        {},
        kDefaultRecorderSampleRate,
        1.0,
    };
    recorderTable()[recorderHandle].defaultPath = path.empty();
    recorderTable()[recorderHandle].owner = owner;
  }
  if (!owner->isMain()) {
    try {
      owner->addCleanup([recorderHandle] { release_recorder(recorderHandle); });
    } catch (...) {
      release_recorder(recorderHandle);
      throw;
    }
  }
  return recorderHandle;
}

std::string recorder_state(NativeMediaRecorderHandle handle) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = recorderTable().find(handle);
  return it == recorderTable().end() ? std::string("inactive") : it->second.state;
}

std::string recorder_mime_type(NativeMediaRecorderHandle handle) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = recorderTable().find(handle);
  return it == recorderTable().end() ? std::string("audio/wav") : it->second.mimeType;
}

double recorder_dropped_samples(NativeMediaRecorderHandle handle) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = recorderTable().find(handle);
  return it == recorderTable().end() ? 0.0 : static_cast<double>(it->second.droppedTotal);
}

void recorder_start(NativeMediaRecorderHandle handle, double timesliceMs) {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = recorderTable().find(handle);
  if (it == recorderTable().end()) return;
  auto &recorder = it->second;
  // An in-memory recording already running keeps going: restarting it would lose audio the app has
  // not taken yet.
  if (recorder.chunked && recorder.state == "recording") return;
  closeRecorderFile(recorder);
  clearChunkedRecorderLocked(recorder);
  recorder.pcm.clear();
  recorder.samplesWritten = 0;
  recorder.writeFailed = false;
  recorder.droppedPending = 0;
  recorder.droppedTotal = 0;
  recorder.chunked = recorder.defaultPath && std::isfinite(timesliceMs) && timesliceMs > 0;
  if (recorder.chunked) {
    const double sliceMs = std::max(timesliceMs, kMinRecorderTimesliceMs);
    const auto frames = static_cast<std::size_t>(std::llround(sliceMs * recorder.sampleRate / 1000.0));
    recorder.sliceSamples = std::max<std::size_t>(1, frames) * static_cast<std::size_t>(recorder.channels);
    recorder.headerPending = isWavMimeType(recorder.mimeType);
    recorder.path.clear();
    recorder.state = "recording";
    return;
  }
  if (recorder.defaultPath) recorder.path = nextDefaultRecordingPath(handle);
  if (openRecorderFile(recorder, handle)) {
    recorder.state = "recording";
  } else {
    recorder.state = "inactive";
  }
}

GeaAudioBlob recorder_stop(NativeMediaRecorderHandle handle) {
  GeaAudioBlob blob;
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = recorderTable().find(handle);
  if (it == recorderTable().end()) return {};
  it->second.state = "inactive";
  blob.path = it->second.path;
  blob.type = it->second.mimeType.empty() ? std::string("audio/wav") : it->second.mimeType;
  blob.size = finalizeRecorderFile(it->second);
  return blob;
}

namespace {
// What stop() still has to hand over for a recording in memory: every chunk not delivered yet, the
// last one included. Empty, and `stop` not due, when there is nothing to stop.
struct ChunkedStop {
  bool chunked = false;
  bool fireStop = false;
  std::vector<RecorderDelivery> deliveries;
};

ChunkedStop stop_chunked(NativeMediaRecorderHandle handle) {
  ChunkedStop result;
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = recorderTable().find(handle);
  if (it == recorderTable().end() || !it->second.chunked) return result;
  auto &recorder = it->second;
  result.chunked = true;
  const bool recording = recorder.state == "recording";
  if (!recording && !recorder.stopPending && recorder.ready.empty()) return result;
  if (recording) endChunkedRecorderLocked(recorder);
  while (!recorder.ready.empty()) {
    result.deliveries.push_back(recorderDelivery(recorder, std::move(recorder.ready.front())));
    recorder.ready.pop_front();
  }
  recorder.stopPending = false;
  result.fireStop = true;
  return result;
}
}  // namespace

void set_recorder_handler(NativeMediaRecorderHandle handle, std::function<void(MediaRecorderDataEvent)> handler) {
  if (!handle) return;
  std::lock_guard<std::mutex> lock(handlersMutex());
  handlersTable()[handle].data.swap(handler);
}

void set_recorder_handler(NativeMediaRecorderHandle handle, std::function<void()> handler) {
  if (!handle) return;
  std::lock_guard<std::mutex> lock(handlersMutex());
  handlersTable()[handle].stop.swap(handler);
}

void set_recorder_handler(NativeMediaRecorderHandle handle, std::function<void(MediaRecorderErrorEvent)> handler) {
  if (!handle) return;
  std::lock_guard<std::mutex> lock(handlersMutex());
  handlersTable()[handle].error.swap(handler);
}

void get_recorder_handler(NativeMediaRecorderHandle handle, std::function<void(MediaRecorderDataEvent)> &handler) {
  std::lock_guard<std::mutex> lock(handlersMutex());
  const auto it = handlersTable().find(handle);
  if (it != handlersTable().end()) handler = it->second.data;
}

void get_recorder_handler(NativeMediaRecorderHandle handle, std::function<void()> &handler) {
  std::lock_guard<std::mutex> lock(handlersMutex());
  const auto it = handlersTable().find(handle);
  if (it != handlersTable().end()) handler = it->second.stop;
}

void get_recorder_handler(NativeMediaRecorderHandle handle, std::function<void(MediaRecorderErrorEvent)> &handler) {
  std::lock_guard<std::mutex> lock(handlersMutex());
  const auto it = handlersTable().find(handle);
  if (it != handlersTable().end()) handler = it->second.error;
}

}  // namespace media

std::vector<std::uint8_t> GeaAudioBlob::arrayBuffer() const {
  if (chunk) return chunk->bytes();
  return readFileBytes(path);
}

std::vector<std::uint8_t> GeaAudioBlob::bytes() const { return arrayBuffer(); }

std::string GeaAudioBlob::text() const {
  auto bytes = arrayBuffer();
  return std::string(bytes.begin(), bytes.end());
}

MediaRecorderStateProperty::operator std::string() const {
  return media::recorder_state(nativeHandle);
}

MediaRecorder::MediaRecorder(MediaStream mediaStream)
    : MediaRecorder(mediaStream, std::string{}, std::string("audio/wav")) {}

MediaRecorder::MediaRecorder(MediaStream mediaStream, const std::string &path, const std::string &mimeType)
    : nativeHandle(media::create_recorder(mediaStream.nativeHandle, path, mimeType)),
      stream(mediaStream),
      state(nativeHandle),
      ondataavailable(nativeHandle),
      onstop(nativeHandle),
      onerror(nativeHandle) {}

std::string MediaRecorder::mimeType() const {
  return media::recorder_mime_type(nativeHandle);
}

void MediaRecorder::start(double timesliceMs) const {
  media::recorder_start(nativeHandle, timesliceMs);
}

void MediaRecorder::stop() const {
  auto chunked = media::stop_chunked(nativeHandle);
  if (chunked.chunked) {
    for (const auto &delivery : chunked.deliveries) dispatchRecorderDelivery(nativeHandle, delivery);
    if (chunked.fireStop) fireRecorderStop(nativeHandle);
  } else {
    const auto blob = media::recorder_stop(nativeHandle);
    if (auto handler = ondataavailable.get()) handler(MediaRecorderDataEvent{blob});
    if (auto handler = onstop.get()) handler();
  }
  // Stopped after its track ended: nothing can fire again.
  releaseFinishedRecorder(nativeHandle);
}

double MediaRecorder::droppedSamples() const { return media::recorder_dropped_samples(nativeHandle); }

std::string MediaStreamTrack::id() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(nativeHandle);
  return it == trackTable().end() ? std::string{} : it->second.id;
}

std::string MediaStreamTrack::kind() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(nativeHandle);
  return it == trackTable().end() ? std::string{} : it->second.kind;
}

std::string MediaStreamTrack::readyState() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(nativeHandle);
  return it == trackTable().end() ? std::string("ended") : it->second.readyState;
}

bool MediaStreamTrack::enabled() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = trackTable().find(nativeHandle);
  return it == trackTable().end() ? false : it->second.enabled;
}

void MediaStreamTrack::setEnabled(bool value) const {
  bool capture = false;
  {
    std::lock_guard<std::mutex> lock(mediaMutex());
    auto it = trackTable().find(nativeHandle);
    if (it == trackTable().end() || it->second.readyState == "ended" || it->second.enabled == value) return;
    capture = it->second.capture;
    it->second.enabled = value;
    if (!value) {
      clearTrackPcm(it->second);
      it->second.videoFrame.reset();
    }
  }
  // Outside the media lock: the capture task itself injects PCM under that lock.
  if (capture) {
    if (value) media::platform_attach_track(nativeHandle);
    else media::platform_detach_track(nativeHandle);
  }
}

void MediaStreamTrack::stop() const {
  bool shouldDetach = false;
  {
    std::lock_guard<std::mutex> lock(mediaMutex());
    auto it = trackTable().find(nativeHandle);
    if (it != trackTable().end()) {
      shouldDetach = it->second.capture && it->second.enabled && it->second.readyState != "ended";
      it->second.readyState = "ended";
      it->second.enabled = false;
      // The entry stays for readyState lookups; the up-to-64 KB PCM ring buffer is freed now.
      clearTrackPcm(it->second);
      it->second.videoFrame.reset();
      for (auto &entry : recorderTable()) {
        if (entry.second.track != nativeHandle) continue;
        if (entry.second.state == "recording") {
          if (entry.second.chunked) endChunkedRecorderFromCaptureLocked(entry.first, entry.second);
          else entry.second.state = "inactive";
        }
        postFinishedRecorderCheckLocked(entry.first, entry.second);
      }
    }
  }
  if (shouldDetach) media::platform_detach_track(nativeHandle);
}

std::string MediaStream::id() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = streamTable().find(nativeHandle);
  return it == streamTable().end() ? std::string{} : it->second.id;
}

std::vector<MediaStreamTrack> MediaStream::getAudioTracks() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  auto it = streamTable().find(nativeHandle);
  std::vector<MediaStreamTrack> result;
  if (it != streamTable().end()) for (auto handle : it->second.tracks) {
    const auto track = trackTable().find(handle);
    if (track != trackTable().end() && track->second.kind == "audio") result.emplace_back(handle);
  }
  return result;
}

std::vector<MediaStreamTrack> MediaStream::getTracks() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = streamTable().find(nativeHandle);
  std::vector<MediaStreamTrack> result;
  if (it != streamTable().end()) for (auto handle : it->second.tracks) result.emplace_back(handle);
  return result;
}

std::vector<MediaStreamTrack> MediaStream::getVideoTracks() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = streamTable().find(nativeHandle);
  std::vector<MediaStreamTrack> result;
  if (it != streamTable().end()) for (auto handle : it->second.tracks) {
    const auto track = trackTable().find(handle);
    if (track != trackTable().end() && track->second.kind == "video") result.emplace_back(handle);
  }
  return result;
}

MediaStreamTrack MediaStream::getTrackById(const std::string &id) const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = streamTable().find(nativeHandle);
  if (it != streamTable().end()) for (auto handle : it->second.tracks) {
    const auto track = trackTable().find(handle);
    if (track != trackTable().end() && track->second.id == id) return MediaStreamTrack(handle);
  }
  return {};
}

bool MediaStream::active() const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = streamTable().find(nativeHandle);
  if (it != streamTable().end()) for (auto handle : it->second.tracks) {
    const auto track = trackTable().find(handle);
    if (track != trackTable().end() && track->second.readyState == "live") return true;
  }
  return false;
}

void MediaStream::addTrack(MediaStreamTrack track) const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = streamTable().find(nativeHandle);
  if (it == streamTable().end() || trackTable().find(track.nativeHandle) == trackTable().end())
    throw std::invalid_argument("addTrack requires a valid stream and track");
  auto &members = it->second.tracks;
  if (std::find(members.begin(), members.end(), track.nativeHandle) == members.end()) members.push_back(track.nativeHandle);
}

void MediaStream::removeTrack(MediaStreamTrack track) const {
  std::lock_guard<std::mutex> lock(mediaMutex());
  const auto it = streamTable().find(nativeHandle);
  if (it == streamTable().end()) throw std::invalid_argument("removeTrack requires a valid stream");
  auto &members = it->second.tracks;
  members.erase(std::remove(members.begin(), members.end(), track.nativeHandle), members.end());
}

}  // namespace gea::host

// Called by the program host when a program is switched out (weak there, so a
// host without media links without it).
extern "C" void gea_host_media_release_program() { gea::host::media::release_all(); }

