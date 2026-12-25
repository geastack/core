// SPDX-License-Identifier: Apache-2.0
// MediaRecorder.start(timeslice) without a path: the recording reaches ondataavailable in memory, one
// timeslice per chunk, the WAV header first and the short tail at stop(); a recorder whose app falls
// behind drops and reports samples instead of holding up capture; a Worker's recorder delivers on the
// Worker; a recorder that can never fire again lets its handlers go. A recorder with a path still writes
// its WAV file.
#include "host/media.h"
#include "host/worker.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace gea::host::media {
void platform_attach_track(NativeMediaTrackHandle) {}
void platform_detach_track(NativeMediaTrackHandle) {}
}  // namespace gea::host::media

namespace {
std::string root;
}

namespace gea::platform::storage {
bool ensureMounted() { return true; }
std::string hostPath(const std::string &path) { return root + path; }
}  // namespace gea::platform::storage

using namespace gea::host;
using gea::host::workers::Context;
using gea::host::workers::ContextScope;

namespace {

constexpr std::size_t kSlice2048 = 32768;  // 2048 ms at 16 kHz, mono

std::uint32_t le32(const std::vector<std::uint8_t> &bytes, std::size_t at) {
  return bytes[at] | (bytes[at + 1] << 8) | (bytes[at + 2] << 16) | (std::uint32_t(bytes[at + 3]) << 24);
}

std::uint16_t le16(const std::vector<std::uint8_t> &bytes, std::size_t at) {
  return static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8));
}

void checkStreamingHeader(const std::vector<std::uint8_t> &bytes) {
  assert(bytes.size() >= 44);
  assert(std::memcmp(bytes.data(), "RIFF", 4) == 0 && std::memcmp(bytes.data() + 8, "WAVE", 4) == 0);
  assert(le32(bytes, 4) == 0xffffffffu);
  assert(std::memcmp(bytes.data() + 12, "fmt ", 4) == 0 && le32(bytes, 16) == 16);
  assert(le16(bytes, 20) == 1 && le16(bytes, 22) == 1);
  assert(le32(bytes, 24) == 16000 && le32(bytes, 28) == 32000);
  assert(le16(bytes, 32) == 2 && le16(bytes, 34) == 16);
  assert(std::memcmp(bytes.data() + 36, "data", 4) == 0 && le32(bytes, 40) == 0xffffffffu);
}

std::int16_t sampleAt(std::uint64_t index) { return static_cast<std::int16_t>((index * 7) % 30011); }

// What a board's capture task does: 20 ms frames into the track.
void inject(NativeMediaTrackHandle track, std::uint64_t &next, std::size_t samples, std::size_t frame = 320) {
  std::vector<std::int16_t> pcm(frame);
  while (samples) {
    const auto count = std::min(frame, samples);
    for (std::size_t i = 0; i < count; ++i) pcm[i] = sampleAt(next + i);
    media::track_inject_pcm(track, pcm.data(), count);
    next += count;
    samples -= count;
  }
}

// The PCM of chunks, in order, after the first chunk's header.
std::vector<std::int16_t> pcmOf(const std::vector<std::vector<std::uint8_t>> &chunks) {
  std::vector<std::int16_t> pcm;
  for (std::size_t i = 0; i < chunks.size(); ++i) {
    const std::size_t skip = i == 0 ? 44 : 0;
    const auto &bytes = chunks[i];
    for (std::size_t at = skip; at + 1 < bytes.size(); at += 2) pcm.push_back(static_cast<std::int16_t>(le16(bytes, at)));
  }
  return pcm;
}

void runMain() { Context::main()->runPending(10000); }

void chunksHeaderAndTail() {
  const auto stream = media::create_stream();
  const auto track = media::stream_audio_track(stream);
  MediaRecorder recorder(MediaStream(stream), std::string{}, "audio/wav");
  std::vector<std::vector<std::uint8_t>> chunks;
  std::vector<std::string> events;
  recorder.ondataavailable = [&](MediaRecorderDataEvent event) {
    assert(event.data.path.empty() && event.data.type == "audio/wav");
    auto bytes = event.data.arrayBuffer();
    assert(bytes == event.data.bytes());
    assert(event.data.size == static_cast<double>(bytes.size()));
    chunks.push_back(std::move(bytes));
    events.push_back("data");
  };
  // A copy of the recorder shares its handlers: `stop` set through the copy fires for the original.
  MediaRecorder copy = recorder;
  copy.onstop = [&] { events.push_back("stop"); };
  assert(static_cast<bool>(recorder.onstop));
  recorder.start(2048);
  assert(static_cast<std::string>(recorder.state) == "recording");

  std::uint64_t next = 0;
  inject(track, next, 80000);
  // Nothing reaches the app on the capture thread; the owner's queue delivers.
  assert(chunks.empty());
  runMain();
  assert(chunks.size() == 2);
  assert(chunks[0].size() == 44 + kSlice2048 * 2 && chunks[1].size() == kSlice2048 * 2);
  checkStreamingHeader(chunks[0]);

  recorder.stop();
  assert(static_cast<std::string>(recorder.state) == "inactive");
  assert(chunks.size() == 3 && chunks[2].size() == (80000 - 2 * kSlice2048) * 2);
  assert((events == std::vector<std::string>{"data", "data", "data", "stop"}));
  const auto pcm = pcmOf(chunks);
  assert(pcm.size() == 80000);
  for (std::size_t i = 0; i < pcm.size(); ++i) assert(pcm[i] == sampleAt(i));
  assert(recorder.droppedSamples() == 0);

  // Stopped, it takes no more audio and fires nothing more.
  inject(track, next, 1000);
  runMain();
  recorder.stop();
  assert(chunks.size() == 3 && events.size() == 4);

  // Started again, the first chunk carries the header again; a stop on a chunk boundary ends with an
  // empty chunk, as in a browser.
  chunks.clear();
  events.clear();
  recorder.start(100);  // 1600 samples
  inject(track, next, 3200);
  runMain();
  assert(chunks.size() == 2 && chunks[0].size() == 44 + 3200 && chunks[1].size() == 3200);
  checkStreamingHeader(chunks[0]);
  recorder.stop();
  assert(chunks.size() == 3 && chunks[2].empty());
  assert((events == std::vector<std::string>{"data", "data", "data", "stop"}));

  // Stopped before any audio: one chunk, the header alone.
  chunks.clear();
  recorder.start(100);
  recorder.stop();
  assert(chunks.size() == 1 && chunks[0].size() == 44);
  media::destroy_stream(stream);
  std::puts("chunks, header and tail OK");
}

void dropsWhenTheAppFallsBehind() {
  const auto stream = media::create_stream();
  const auto track = media::stream_audio_track(stream);
  MediaRecorder recorder(MediaStream(stream), std::string{}, "audio/wav");
  std::vector<std::vector<std::uint8_t>> chunks;
  std::vector<double> errors;
  std::vector<std::string> events;
  recorder.ondataavailable = [&](MediaRecorderDataEvent event) {
    chunks.push_back(event.data.arrayBuffer());
    events.push_back("data");
  };
  recorder.onerror = [&](MediaRecorderErrorEvent event) {
    assert(!event.message.empty());
    errors.push_back(event.droppedSamples);
    events.push_back("error");
  };
  recorder.onstop = [&] { events.push_back("stop"); };
  recorder.start(2048);

  // The app takes nothing for 40 s. The backlog holds 1 MiB: 15 waiting chunks and the full one.
  const std::size_t held = (media::kRecorderBacklogBytes / (kSlice2048 * 2)) * kSlice2048;
  std::uint64_t next = 0;
  inject(track, next, 640000);
  assert(recorder.droppedSamples() == static_cast<double>(640000 - held));
  assert(chunks.empty());
  runMain();
  assert(chunks.size() == held / kSlice2048 - 1 && errors.empty());

  // Capture goes on: the full chunk leaves, and the gap is reported before the chunk after it.
  const std::uint64_t resumed = next;
  inject(track, next, 500);
  runMain();
  assert(chunks.size() == held / kSlice2048 && errors.empty());
  recorder.stop();
  assert(errors.size() == 1 && errors[0] == static_cast<double>(640000 - held));
  assert(events[events.size() - 3] == "error" && events[events.size() - 2] == "data" && events.back() == "stop");
  const auto pcm = pcmOf(chunks);
  assert(pcm.size() == held + 500);
  for (std::size_t i = 0; i < held; ++i) assert(pcm[i] == sampleAt(i));
  for (std::size_t i = 0; i < 500; ++i) assert(pcm[held + i] == sampleAt(resumed + i));
  media::destroy_stream(stream);
  std::puts("drops reported before the chunk after the gap OK");
}

void trackEndStopsTheRecording() {
  const auto stream = media::create_stream();
  const auto track = media::stream_audio_track(stream);
  MediaRecorder recorder(MediaStream(stream), std::string{}, "audio/wav");
  std::vector<std::vector<std::uint8_t>> chunks;
  std::vector<std::string> events;
  recorder.ondataavailable = [&](MediaRecorderDataEvent event) {
    chunks.push_back(event.data.arrayBuffer());
    events.push_back("data");
  };
  recorder.onstop = [&] { events.push_back("stop"); };
  recorder.start(2048);
  std::uint64_t next = 0;
  inject(track, next, 1000);
  MediaStreamTrack(track).stop();
  assert(static_cast<std::string>(recorder.state) == "inactive");
  assert(events.empty());
  runMain();
  assert(chunks.size() == 1 && chunks[0].size() == 44 + 2000);
  assert((events == std::vector<std::string>{"data", "stop"}));
  recorder.stop();
  assert(events.size() == 2);
  media::destroy_stream(stream);
  std::puts("a track ending stops the recording OK");
}

void pathRecordingUnchanged() {
  const auto stream = media::create_stream();
  const auto track = media::stream_audio_track(stream);
  const std::string path = "/recorder-test/path.wav";
  std::remove((root + path).c_str());
  MediaRecorder recorder(MediaStream(stream), path, "audio/wav");
  std::vector<GeaAudioBlob> blobs;
  int stops = 0;
  recorder.ondataavailable = [&](MediaRecorderDataEvent event) { blobs.push_back(event.data); };
  recorder.onstop = [&] { ++stops; };
  recorder.start(2048);  // A timeslice is ignored when there is a path.
  std::uint64_t next = 0;
  inject(track, next, 5000);
  runMain();
  assert(blobs.empty());
  recorder.stop();
  assert(blobs.size() == 1 && stops == 1);
  assert(blobs[0].path == path && blobs[0].size == 44 + 10000);
  const auto bytes = blobs[0].arrayBuffer();
  assert(bytes.size() == 44 + 10000 && le32(bytes, 4) == 36 + 10000 && le32(bytes, 40) == 10000);
  std::remove((root + path).c_str());
  media::destroy_stream(stream);
  std::puts("a recording with a path still writes its file OK");
}

// Handlers that hold `token`; the weak pointer tells when the recorder let them go.
std::weak_ptr<int> setHandlers(MediaRecorder &recorder, int &events) {
  auto token = std::make_shared<int>(0);
  recorder.ondataavailable = [token, &events](MediaRecorderDataEvent) { ++events; };
  recorder.onstop = [token, &events] { ++events; };
  recorder.onerror = [token](MediaRecorderErrorEvent) {};
  return token;
}

void finishedRecorderReleasesItsHandlers() {
  std::uint64_t next = 0;
  {
    // Stopped, then its track ends: nothing can fire again.
    const auto stream = media::create_stream();
    const auto track = media::stream_audio_track(stream);
    MediaRecorder recorder(MediaStream(stream), std::string{}, "audio/wav");
    int events = 0;
    const auto token = setHandlers(recorder, events);
    recorder.start(2048);
    inject(track, next, 40000);
    runMain();
    recorder.stop();
    assert(events == 3 && !token.expired());  // the track is live: start() may come again
    MediaStreamTrack(track).stop();
    runMain();
    assert(token.expired());
    assert(static_cast<std::string>(recorder.state) == "inactive" && recorder.droppedSamples() == 0);
    recorder.stop();
    assert(events == 3);
    media::destroy_stream(stream);
  }
  {
    // Its track ends while it records: released after the last chunk and `stop`.
    const auto stream = media::create_stream();
    const auto track = media::stream_audio_track(stream);
    MediaRecorder recorder(MediaStream(stream), std::string{}, "audio/wav");
    int events = 0;
    const auto token = setHandlers(recorder, events);
    recorder.start(2048);
    inject(track, next, 40000);
    MediaStreamTrack(track).stop();
    assert(!token.expired());
    runMain();
    assert(events == 3 && token.expired());
    media::destroy_stream(stream);
  }
  {
    // A recorder with a path, its stream destroyed after stop().
    const auto stream = media::create_stream();
    const auto track = media::stream_audio_track(stream);
    const std::string path = "/recorder-test/released.wav";
    MediaRecorder recorder(MediaStream(stream), path, "audio/wav");
    int events = 0;
    const auto token = setHandlers(recorder, events);
    recorder.start();
    inject(track, next, 1000);
    recorder.stop();
    assert(events == 2 && !token.expired());
    media::destroy_stream(stream);
    runMain();
    assert(token.expired());
    std::remove((root + path).c_str());
  }
  std::puts("a finished recorder releases its handlers OK");
}

void workerOwnsTheRecorder() {
  auto owner = Context::create("recorder-owner");
  std::atomic<bool> ready{false}, quit{false}, finished{false}, wrongThread{false};
  std::atomic<int> chunks{0}, stops{0};
  std::atomic<std::size_t> bytes{0};
  std::atomic<NativeMediaRecorderHandle> handle{0};
  std::atomic<NativeMediaTrackHandle> track{0};
  std::thread worker([&] {
    ContextScope scope(owner);
    const auto self = std::this_thread::get_id();
    const auto stream = media::get_user_media_audio();
    MediaRecorder recorder(MediaStream(stream), std::string{}, "audio/wav");
    recorder.ondataavailable = [&, self](MediaRecorderDataEvent event) {
      if (std::this_thread::get_id() != self) wrongThread = true;
      bytes += event.data.arrayBuffer().size();
      ++chunks;
    };
    recorder.onstop = [&, self] {
      if (std::this_thread::get_id() != self) wrongThread = true;
      ++stops;
    };
    recorder.start(100);
    handle = recorder.nativeHandle;
    track = media::stream_audio_track(stream);
    ready = true;
    while (!quit) {
      owner->runPending(5);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    owner->finish();
    finished = true;
  });
  while (!ready) std::this_thread::sleep_for(std::chrono::milliseconds(1));

  // This thread stands in for the capture task.
  std::uint64_t next = 0;
  inject(track, next, 16000);
  for (int i = 0; i < 5000 && chunks < 10; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  assert(chunks == 10 && bytes == 44 + 32000);
  // stop() on the owner, as the Worker's own code would call it.
  const auto recorderHandle = handle.load();
  owner->post([recorderHandle] { MediaRecorder(static_cast<double>(recorderHandle)).stop(); });
  for (int i = 0; i < 5000 && stops < 1; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  assert(stops == 1 && chunks == 11 && !wrongThread);

  // A recording still running when the Worker ends is released on the Worker, handlers and all.
  owner->post([recorderHandle] { MediaRecorder(static_cast<double>(recorderHandle)).start(100); });
  for (int i = 0; i < 5000 && media::recorder_state(recorderHandle) != "recording"; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  inject(track, next, 800);
  quit = true;
  worker.join();
  assert(finished);
  assert(media::recorder_state(recorderHandle) == "inactive");
  std::function<void(MediaRecorderDataEvent)> data;
  media::get_recorder_handler(recorderHandle, data);
  assert(!data && !wrongThread);
  // Capture after the Worker ended goes nowhere.
  inject(track, next, 3200);
  std::puts("a Worker's recorder delivers on the Worker OK");
}

}  // namespace

int main(int argc, char **argv) {
  root = argc > 1 ? argv[1] : ".";
  chunksHeaderAndTail();
  dropsWhenTheAppFallsBehind();
  trackEndStopsTheRecording();
  pathRecordingUnchanged();
  finishedRecorderReleasesItsHandlers();
  workerOwnsTheRecorder();
  std::puts("media recorder chunks OK");
  return 0;
}
