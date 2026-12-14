#pragma once

#ifdef __cplusplus

#include <cstddef>
#include <cstdint>
#include <string>
#include <functional>

// Physical capture/mixer clock shared by the board driver and native hosts.
// AudioContext and network PCM may use other rates through their resamplers.
#ifndef GEA_AUDIO_DEVICE_SAMPLE_RATE
#define GEA_AUDIO_DEVICE_SAMPLE_RATE 16000
#endif

namespace gea::platform::audio {

inline constexpr int deviceSampleRate = GEA_AUDIO_DEVICE_SAMPLE_RATE;
static_assert(deviceSampleRate >= 8000 && deviceSampleRate <= 48000,
              "Audio device sample rate must be between 8000 and 48000 Hz");

enum class OscillatorType {
	Sine = 0,
	Square = 1,
	Sawtooth = 2,
	Triangle = 3,
};

using NativeAudioHandle = std::uintptr_t;

class AudioParam {
public:
	explicit AudioParam(NativeAudioHandle oscillator = 0);
	double value() const;
	void setValue(double value);
	void setValueAtTime(double value, double start_time);

private:
	NativeAudioHandle oscillator_;
};

class AudioNode {
public:
	NativeAudioHandle nativeId() const;

protected:
	explicit AudioNode(NativeAudioHandle native);

private:
	NativeAudioHandle native_;
};

class AudioDestinationNode : public AudioNode {
public:
	explicit AudioDestinationNode(NativeAudioHandle native = 0);
};

class OscillatorNode : public AudioNode {
public:
	explicit OscillatorNode(NativeAudioHandle native = 0);

	OscillatorType type() const;
	void setType(OscillatorType type);
	void connect(const AudioDestinationNode &destination);
	void start(double when = 0.0);
	void stop(double when = 0.0);

	AudioParam frequency;
};

class AudioContext {
public:
	double currentTime() const;
	AudioDestinationNode destination() const;
	OscillatorNode createOscillator() const;
};

class AudioSystem {
public:
	static AudioContext sharedContext();
	static int volume();
	static void setVolume(int volume_percent);
	// True on a board with a speaker path (volume() means something).
	static bool hasOutput();
	static bool playFile(const std::string &path);
	// File playback with a position. One file plays at a time: playFile and
	// playFileFrom replace whatever file was playing. playFileFrom starts
	// `seconds` into the file (clamped to [0, length]); starting at or past the
	// end reports success and finishes at once. Called while a file plays it
	// re-schedules from the new offset (a seek).
	// host/audio.cpp holds weak fallbacks for backends that cannot seek:
	// playFileFrom plays from the start, the position reads 0, the duration
	// NaN and the file never reports finished.
	static bool playFileFrom(const std::string &path, double seconds);
	// Seconds into the file last started with playFile/playFileFrom: live while
	// it plays, held after stopPlayback(), its length once it has finished, 0
	// when no file was started.
	static double playbackPosition();
	// Length of `path` in seconds, NaN when it cannot be opened or measured.
	static double playbackDuration(const std::string &path);
	// The file last started played to its end. False while it plays, after
	// stopPlayback(), and before any file was started.
	static bool playbackFinished();
	static bool playPcm(const std::int16_t *samples, std::size_t sample_count, int sample_rate, int channels);
	static void stopPlayback();
	static void flushPlayback();
	// Finite interleaved PCM at the source rate. A nonzero handle owns a
	// snapshot until completion and can be cancelled with stopPcmStream.
	static std::uint64_t playPcmClip(const std::int16_t *samples, std::size_t count, int rate, int channels);
	// Continuous mono source at deviceSampleRate; zero means the platform could not attach it.
	static std::uint64_t playPcmStream(std::function<std::size_t(std::int16_t*, std::size_t)> pull);
	// The same with `channels` 1 or 2: a stereo source fills interleaved
	// left/right frames (pull(out, frames) -> frames). A platform without a
	// stereo output plays it folded to mono.
	static std::uint64_t playPcmStream(std::function<std::size_t(std::int16_t*, std::size_t)> pull, int channels);
	static void stopPcmStream(std::uint64_t stream);
	static bool pcmStreamSettled(std::uint64_t stream);
	// Maximum mixer and device buffering delays, in seconds.
	static double processingLatency();
	static double outputLatency();
};

#ifdef GEA_AUDIO_DRIVER_INTERNAL
class OutputDriver {
public:
	static bool open(int sample_rate, int channels, int bits_per_sample);
	static bool write(const std::int16_t *pcm, std::size_t sample_count, int timeout_ms);
	static void close();
	static bool flush();
	static int volume();
	static void setVolume(int volume_percent);
	// False from a board's audio_absent/stub driver; true otherwise.
	static bool present();
	static double outputLatency(int sample_rate);
};
#endif

}  // namespace gea::platform::audio

#endif
