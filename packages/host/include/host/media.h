// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>
#include "host/video_pixels.h"

namespace gea::host {

using NativeMediaStreamHandle = std::uint32_t;
using NativeMediaTrackHandle = std::uint32_t;
using NativeMediaRecorderHandle = std::uint32_t;

class MediaStreamTrack {
 public:
  NativeMediaTrackHandle nativeHandle = 0;

  constexpr MediaStreamTrack() = default;
  explicit MediaStreamTrack(NativeMediaTrackHandle h) : nativeHandle(h) {}
  explicit MediaStreamTrack(double h) : nativeHandle(static_cast<NativeMediaTrackHandle>(h)) {}
  constexpr operator double() const { return static_cast<double>(nativeHandle); }

  template <typename Value>
  static MediaStreamTrack __gea_native_from_value(const Value &value) {
    if constexpr (requires { static_cast<double>(value); }) return MediaStreamTrack(static_cast<double>(value));
    else return MediaStreamTrack{};
  }

  std::string id() const;
  std::string kind() const;
  std::string readyState() const;
  bool enabled() const;
  void setEnabled(bool value) const;
  void stop() const;
};

class MediaStream {
 public:
  NativeMediaStreamHandle nativeHandle = 0;

  constexpr MediaStream() = default;
  explicit MediaStream(NativeMediaStreamHandle h) : nativeHandle(h) {}
  explicit MediaStream(double h) : nativeHandle(static_cast<NativeMediaStreamHandle>(h)) {}
  constexpr operator double() const { return static_cast<double>(nativeHandle); }

  template <typename Value>
  static MediaStream __gea_native_from_value(const Value &value) {
    if constexpr (requires { static_cast<double>(value); }) return MediaStream(static_cast<double>(value));
    else return MediaStream{};
  }

  std::string id() const;
  std::vector<MediaStreamTrack> getAudioTracks() const;
  std::vector<MediaStreamTrack> getVideoTracks() const;
  std::vector<MediaStreamTrack> getTracks() const;
  MediaStreamTrack getTrackById(const std::string &id) const;
  bool active() const;
  void addTrack(MediaStreamTrack track) const;
  void removeTrack(MediaStreamTrack track) const;
};

namespace media {
// One timeslice of a recording held in memory (PSRAM on a board that has it): the WAV header on the
// first one, then PCM. Defined in media.cpp; a blob only shares it.
struct RecordedChunk;
}  // namespace media

// What `ondataavailable` hands the app: the recording's file (`path`), or with `start(timeslice)` and no
// path, one timeslice of it in memory (`path` empty).
struct GeaAudioBlob {
  std::string path;
  std::string type = "audio/wav";
  double size = 0.0;
  std::shared_ptr<const media::RecordedChunk> chunk;

  template <typename Value>
  static GeaAudioBlob __gea_native_from_value(const Value &) { return {}; }

  // The chunk's bytes, or the file's.
  std::vector<std::uint8_t> arrayBuffer() const;
  std::vector<std::uint8_t> bytes() const;
  std::string text() const;
};

struct MediaRecorderDataEvent {
  GeaAudioBlob data;
};

// What `onerror` hands the app. The one error is lost audio: the app took the recorder's chunks more
// slowly than it recorded, the backlog held in memory filled, and `droppedSamples` samples were dropped
// just before the next chunk.
struct MediaRecorderErrorEvent {
  std::string message;
  double droppedSamples = 0.0;

  template <typename Value>
  static MediaRecorderErrorEvent __gea_native_from_value(const Value &) { return {}; }
};

// One row of `navigator.mediaDevices.enumerateDevices()`.
struct MediaDeviceInfo {
  std::string deviceId;
  std::string kind;
  std::string label;
  std::string groupId;
  // Input channels the device has (0 when the platform cannot tell); a Gea extension over the browser's list.
  double channelCount = 0;

  template <typename Value>
  static MediaDeviceInfo __gea_native_from_value(const Value &) { return {}; }
};

namespace media {
template <typename Options>
std::string recorder_path_from_options(const Options &options);

template <typename Options>
std::string recorder_mime_from_options(const Options &options);
}  // namespace media

struct MediaRecorderStateProperty {
  NativeMediaRecorderHandle nativeHandle = 0;

  constexpr MediaRecorderStateProperty() = default;
  explicit constexpr MediaRecorderStateProperty(NativeMediaRecorderHandle handle) : nativeHandle(handle) {}

  operator std::string() const;
};

namespace media {
// A recorder's handlers live in a table keyed by its handle, not in the MediaRecorder value, so every
// copy of a recorder sees the handler set through any other, and audio that arrives after `start()`
// returns still finds it. They are called only on the thread that created the recorder.
void set_recorder_handler(NativeMediaRecorderHandle handle, std::function<void(MediaRecorderDataEvent)> handler);
void set_recorder_handler(NativeMediaRecorderHandle handle, std::function<void()> handler);
void set_recorder_handler(NativeMediaRecorderHandle handle, std::function<void(MediaRecorderErrorEvent)> handler);
void get_recorder_handler(NativeMediaRecorderHandle handle, std::function<void(MediaRecorderDataEvent)> &handler);
void get_recorder_handler(NativeMediaRecorderHandle handle, std::function<void()> &handler);
void get_recorder_handler(NativeMediaRecorderHandle handle, std::function<void(MediaRecorderErrorEvent)> &handler);
}  // namespace media

// `recorder.ondataavailable = handler` and its siblings: assignment stores the handler for the recorder's
// handle; reading gives it back.
template <typename Signature>
struct MediaRecorderHandlerProperty {
  using Function = std::function<Signature>;
  NativeMediaRecorderHandle nativeHandle = 0;

  constexpr MediaRecorderHandlerProperty() = default;
  explicit constexpr MediaRecorderHandlerProperty(NativeMediaRecorderHandle handle) : nativeHandle(handle) {}

  const MediaRecorderHandlerProperty &operator=(Function handler) const {
    media::set_recorder_handler(nativeHandle, std::move(handler));
    return *this;
  }
  Function get() const {
    Function handler;
    media::get_recorder_handler(nativeHandle, handler);
    return handler;
  }
  operator Function() const { return get(); }
  explicit operator bool() const { return static_cast<bool>(get()); }
};

class MediaRecorder {
 public:
  NativeMediaRecorderHandle nativeHandle = 0;
  MediaStream stream;
  mutable MediaRecorderStateProperty state;
  mutable MediaRecorderHandlerProperty<void(MediaRecorderDataEvent)> ondataavailable;
  mutable MediaRecorderHandlerProperty<void()> onstop;
  mutable MediaRecorderHandlerProperty<void(MediaRecorderErrorEvent)> onerror;

  MediaRecorder() = default;
  explicit MediaRecorder(double handle)
      : nativeHandle(static_cast<NativeMediaRecorderHandle>(handle)),
        state(nativeHandle),
        ondataavailable(nativeHandle),
        onstop(nativeHandle),
        onerror(nativeHandle) {}
  explicit MediaRecorder(MediaStream mediaStream);
  // As MediaStream's: a `MediaRecorder | null` holds handle 0 for null.
  constexpr operator double() const { return static_cast<double>(nativeHandle); }

  template <typename Options>
  MediaRecorder(MediaStream mediaStream, const Options &options)
      : MediaRecorder(mediaStream, media::recorder_path_from_options(options), media::recorder_mime_from_options(options)) {}

  MediaRecorder(MediaStream mediaStream, const std::string &path, const std::string &mimeType = "audio/wav");

  std::string mimeType() const;
  // Without a path, a positive timeslice hands the recording to `ondataavailable` in memory, one
  // timeslice at a time; with a path, or without a timeslice, the recorder writes a WAV file.
  void start(double timesliceMs = 0.0) const;
  void stop() const;
  // Samples lost since start() because the app fell behind (see MediaRecorderErrorEvent).
  double droppedSamples() const;

  template <typename Value>
  static MediaRecorder __gea_native_from_value(const Value &value) {
    if constexpr (requires { static_cast<double>(value); }) return MediaRecorder(static_cast<double>(value));
    else return MediaRecorder{};
  }
};

namespace media {

NativeMediaStreamHandle create_stream();
// Stream membership is independent of the capture/receiver that owns a track.
NativeMediaStreamHandle create_stream_from_tracks(const std::vector<MediaStreamTrack> &tracks);
inline MediaStream create_media_stream() { return MediaStream(create_stream_from_tracks({})); }
inline MediaStream create_media_stream(const MediaStream &source) {
  return MediaStream(create_stream_from_tracks(source.getTracks()));
}
template <typename Tracks>
MediaStream create_media_stream(const Tracks &tracks) {
  if constexpr (requires { tracks.has_value(); *tracks; }) {
    return tracks.has_value() ? create_media_stream(*tracks) : create_media_stream();
  } else if constexpr (requires { tracks.size(); tracks.at(0); }) {
    std::vector<MediaStreamTrack> items;
    items.reserve(tracks.size());
    for (std::size_t i = 0; i < tracks.size(); ++i) items.push_back(tracks.at(i));
    return MediaStream(create_stream_from_tracks(items));
  } else if constexpr (requires { tracks.get(); *tracks; }) {
    return tracks.get() ? create_media_stream(*tracks) : create_media_stream();
  } else {
    static_assert(sizeof(Tracks) == 0, "MediaStream initializer must be a stream or a track sequence");
  }
}
// Received RTP audio must never attach to the microphone capture driver.
NativeMediaStreamHandle create_remote_stream();
NativeMediaStreamHandle create_remote_video_stream();
void destroy_stream(NativeMediaStreamHandle handle);
NativeMediaTrackHandle stream_audio_track(NativeMediaStreamHandle handle);

// Decoders publish ownership once. Every sink sees the newest immutable frame;
// a slow renderer cannot build a playback backlog or consume another sink's frame.
// RGB565 is logical host-endian unless panelEndian is set by a decoder for
// a matching embedded display. Other consumers normalize before conversion.
struct VideoFrame {
  std::uint32_t width = 0, height = 0;
  std::uint32_t timestampMs = 0;
  std::uint64_t sequence = 0;
  bool panelEndian = false;
  VideoPixels rgb565;
};
bool publish_video_frame(NativeMediaTrackHandle handle, std::shared_ptr<VideoFrame> frame);
std::shared_ptr<const VideoFrame> latest_video_frame(NativeMediaTrackHandle handle);

void track_inject_pcm(NativeMediaTrackHandle handle, const std::int16_t *samples, std::size_t count);
std::size_t track_read_pcm(NativeMediaTrackHandle handle, std::int16_t *samples, std::size_t max_samples);

// Each sink gets its own cursor into the bounded track buffer. A new sink
// starts at live audio, not at samples retained for an existing consumer.
class TrackPcmReader {
 public:
  explicit TrackPcmReader(NativeMediaTrackHandle track, bool includeBuffered = false);
  ~TrackPcmReader();
  TrackPcmReader(const TrackPcmReader &) = delete;
  TrackPcmReader &operator=(const TrackPcmReader &) = delete;
  TrackPcmReader(TrackPcmReader &&other) noexcept;
  TrackPcmReader &operator=(TrackPcmReader &&other) noexcept;
  std::size_t read(std::int16_t *samples, std::size_t count);
  std::uint64_t droppedSamples() const;
  std::size_t pendingSamples() const;
  void beginDrain();
  void discardBuffered();

 private:
  void release();
  NativeMediaTrackHandle track_ = 0;
  std::uint64_t reader_ = 0;
};

NativeMediaStreamHandle get_user_media_audio();
// Captures from `deviceId` (an `audioinput` id from enumerate_devices; "" or "default" is the system default).
NativeMediaStreamHandle get_user_media_audio(const std::string &deviceId);
// As above, recording only input `channel` (0-based) of that device; a negative channel mixes them all.
NativeMediaStreamHandle get_user_media_audio(const std::string &deviceId, int channel);
// The thread that calls create_recorder owns the recorder: its handlers run there. A recorder made on a
// Worker is stopped and released when that Worker ends.
NativeMediaRecorderHandle create_recorder(NativeMediaStreamHandle stream, const std::string &path, const std::string &mimeType);
std::string recorder_state(NativeMediaRecorderHandle handle);
std::string recorder_mime_type(NativeMediaRecorderHandle handle);
// timesliceMs > 0 on a recorder without a path records in memory; see MediaRecorder::start.
void recorder_start(NativeMediaRecorderHandle handle, double timesliceMs = 0.0);
GeaAudioBlob recorder_stop(NativeMediaRecorderHandle handle);
double recorder_dropped_samples(NativeMediaRecorderHandle handle);
// The most audio, in bytes, a recorder holds for an app that has not taken it yet, counting the
// timeslice being filled. It is never less than two timeslices.
inline constexpr std::size_t kRecorderBacklogBytes = 1024 * 1024;

// Recorder options arrive as a plain struct, or from an app as a generated record that geatsc passes
// as gea::Optional<gea::Ref<Record>> with gea::Optional<std::string> fields. recorder_option unwraps
// each layer, so `new MediaRecorder(stream, { path })` from TS is honoured.
template <typename Value>
std::string option_string(const Value &value, const std::string &fallback) {
  if constexpr (requires { value.has_value(); *value; }) {
    return value.has_value() ? std::string(*value) : fallback;
  } else {
    return std::string(value);
  }
}

template <typename Options, typename Field>
std::string recorder_option(const Options &options, Field field, const std::string &fallback) {
  if constexpr (requires { options.has_value(); *options; }) {
    return options.has_value() ? recorder_option(*options, field, fallback) : fallback;
  } else if constexpr (requires { options.get(); *options; }) {
    return options.get() ? recorder_option(*options, field, fallback) : fallback;
  } else if constexpr (requires { field(options); }) {
    return option_string(field(options), fallback);
  } else {
    return fallback;
  }
}

template <typename Options>
std::string recorder_path_from_options(const Options &options) {
  return recorder_option(options, [](const auto &record) -> decltype(record.path) { return record.path; }, {});
}

template <typename Options>
std::string recorder_mime_from_options(const Options &options) {
  return recorder_option(
      options, [](const auto &record) -> decltype(record.mimeType) { return record.mimeType; }, "audio/wav");
}

// The capture devices this platform has: the system default input first, as deviceId "default", then every
// audio input. The platform supplies the inputs (platform_input_devices); a target without one returns nothing.
std::vector<MediaDeviceInfo> enumerate_devices();
std::vector<MediaDeviceInfo> platform_input_devices();

// The input the newest capture asked for ("" is the system default). The platform capture reads it when it
// starts, and a request for a different device restarts a running capture on that device.
std::string requested_input_device();
// The input channel (0-based) the newest capture asked for; negative mixes every channel.
int requested_input_channel();
void platform_input_device_changed();

// `deviceId` out of a MediaStreamConstraints-shaped value from
// `navigator.mediaDevices.getUserMedia({...})`, whatever layers geatsc wraps it in: an optional, a record
// reference, the `boolean | { deviceId, ... }` union of `audio`, and ConstrainDeviceId's
// `string | { exact, ideal }`. Anything without one is "".
template <typename Value>
std::string constraint_device_id(const Value &value);

// A tagged union's `is<I>()` names no arm past its last one, so the walk stops at `arity`.
template <std::size_t Arm, typename Union>
std::string constraint_device_id_arm(const Union &value) {
  if constexpr (Arm >= Union::arity) {
    return {};
  } else {
    if (value.template is<Arm>()) return constraint_device_id(value.template get<Arm>());
    return constraint_device_id_arm<Arm + 1>(value);
  }
}

template <typename Value>
std::string constraint_device_id(const Value &value) {
  if constexpr (std::is_same_v<std::decay_t<Value>, bool> || std::is_arithmetic_v<std::decay_t<Value>>) {
    return {};
  } else if constexpr (std::is_constructible_v<std::string, const Value &>) {
    return std::string(value);
  } else if constexpr (requires { value.has_value(); *value; }) {
    return value.has_value() ? constraint_device_id(*value) : std::string();
  } else if constexpr (requires { value.get(); *value; }) {
    return value.get() ? constraint_device_id(*value) : std::string();
  } else if constexpr (requires { std::decay_t<Value>::arity; value.template is<0>(); }) {
    return constraint_device_id_arm<0>(value);
  } else if constexpr (requires { value.audio; }) {
    return constraint_device_id(value.audio);
  } else if constexpr (requires { value.deviceId; }) {
    return constraint_device_id(value.deviceId);
  } else if constexpr (requires { value.exact; value.ideal; }) {
    const auto exact = constraint_device_id(value.exact);
    return exact.empty() ? constraint_device_id(value.ideal) : exact;
  } else if constexpr (requires { value.exact; }) {
    return constraint_device_id(value.exact);
  } else if constexpr (requires { value.ideal; }) {
    return constraint_device_id(value.ideal);
  } else {
    return {};
  }
}

// The `channel` (a Gea extension: the 0-based input channel to record) out of the same constraints; -1 when
// absent, which mixes every channel.
template <typename Value>
int constraint_channel(const Value &value);

template <std::size_t Arm, typename Union>
int constraint_channel_arm(const Union &value) {
  if constexpr (Arm >= Union::arity) {
    return -1;
  } else {
    if (value.template is<Arm>()) return constraint_channel(value.template get<Arm>());
    return constraint_channel_arm<Arm + 1>(value);
  }
}

template <typename Value>
int constraint_channel(const Value &value) {
  if constexpr (std::is_same_v<std::decay_t<Value>, bool>) {
    return -1;
  } else if constexpr (std::is_arithmetic_v<std::decay_t<Value>>) {
    return value >= 0 ? static_cast<int>(value) : -1;
  } else if constexpr (requires { value.has_value(); *value; }) {
    return value.has_value() ? constraint_channel(*value) : -1;
  } else if constexpr (requires { value.get(); *value; }) {
    return value.get() ? constraint_channel(*value) : -1;
  } else if constexpr (requires { std::decay_t<Value>::arity; value.template is<0>(); }) {
    return constraint_channel_arm<0>(value);
  } else if constexpr (requires { value.audio; }) {
    return constraint_channel(value.audio);
  } else if constexpr (requires { value.channel; }) {
    return constraint_channel(value.channel);
  } else {
    return -1;
  }
}

template <typename Constraints>
NativeMediaStreamHandle get_user_media_audio(const Constraints &constraints) {
  return get_user_media_audio(constraint_device_id(constraints), constraint_channel(constraints));
}

}  // namespace media

}  // namespace gea::host
