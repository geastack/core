// HTMLAudioElement file playback: currentTime (live, held, seek), duration,
// paused/ended at the end of the file, and which element owns the single
// platform file player. The platform file player is a fake driven by a manual
// clock, so every expectation is exact.
#include "host/audio.h"
#include "platform/file_cache.h"
#include "ui/node.h"

#include <cassert>
#include <cmath>
#include <limits>
#include <string>

namespace {
constexpr double kLength = 2.0;
double now = 0;
bool playing = false, finished = false;
double startOffset = 0, startClock = 0, held = 0;
int starts = 0, stops = 0, durationReads = 0;
double lastFrom = -1;
std::string lastPath;

double position() {
  if (finished) return kLength;
  if (!playing) return held;
  return std::fmin(kLength, startOffset + now - startClock);
}
bool known(const std::string& path) { return path == "clip.wav" || path == "other.wav"; }
} // namespace

namespace gea::platform::audio {
bool AudioSystem::playFileFrom(const std::string& path, double seconds) {
  if (!known(path)) return false;
  ++starts;
  lastFrom = seconds;
  lastPath = path;
  const double start = std::fmin(kLength, std::fmax(0.0, seconds));
  finished = start >= kLength;
  playing = !finished;
  held = start;
  startOffset = start;
  startClock = now;
  return true;
}
bool AudioSystem::playFile(const std::string& path) { return playFileFrom(path, 0); }
double AudioSystem::playbackPosition() { return position(); }
double AudioSystem::playbackDuration(const std::string& path) {
  ++durationReads;
  return known(path) ? kLength : std::numeric_limits<double>::quiet_NaN();
}
bool AudioSystem::playbackFinished() {
  if (playing && position() >= kLength) finished = true;
  return finished;
}
void AudioSystem::stopPlayback() {
  if (playing) held = position();
  playing = false;
  finished = false;
  ++stops;
}
} // namespace gea::platform::audio
namespace gea::platform::storage {
bool ensureMounted() { return false; }
std::string hostPath(const std::string& path) { return path; }
} // namespace gea::platform::storage
namespace gea::embedded::ui {
const char* NodeHandle::getAttribute(const char*) const { return ""; }
void NodeHandle::setAttribute(const char*, const char*) const {}
} // namespace gea::embedded::ui

static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

int main() {
  using gea::host::HTMLAudioElement;

  // No src: nothing to measure.
  auto empty = HTMLAudioElement::create();
  assert(std::isnan(empty.duration()) && empty.currentTime() == 0 && empty.paused() && !empty.ended());

  // Before the first play: position 0, length known from src.
  HTMLAudioElement audio(std::string("clip.wav"));
  assert(audio.currentTime() == 0 && audio.paused() && !audio.ended());
  assert(near(audio.duration(), kLength));
  const int readsAfterFirst = durationReads;
  (void)audio.duration();
  assert(durationReads == readsAfterFirst);  // read once, not per query

  // Live while playing.
  assert(audio.play() && near(lastFrom, 0) && !audio.paused());
  now = 0.5;
  assert(near(audio.currentTime(), 0.5));

  // play() while playing is a no-op, not a restart.
  const int startsBefore = starts;
  assert(audio.play() && starts == startsBefore);

  // pause() holds the position; play() resumes there.
  audio.pause();
  assert(audio.paused() && near(audio.currentTime(), 0.5) && stops == 1);
  now = 1.0;
  assert(near(audio.currentTime(), 0.5));
  assert(audio.play() && near(lastFrom, 0.5));
  now = 1.2;
  assert(near(audio.currentTime(), 0.7));

  // Seek while playing: re-schedules from the target and keeps playing.
  audio.setCurrentTime(1.5);
  assert(near(lastFrom, 1.5) && !audio.paused() && near(audio.currentTime(), 1.5));
  now = 1.4;
  assert(near(audio.currentTime(), 1.7) && !audio.ended());

  // Playing to the end: paused and ended turn true, position is the length.
  now = 1.8;
  assert(audio.ended() && audio.paused() && near(audio.currentTime(), kLength));

  // play() after the end restarts at 0.
  assert(audio.play() && near(lastFrom, 0) && !audio.ended() && !audio.paused());

  // Seek while paused: no playback, the next play() starts there.
  now = 2.0;
  audio.pause();
  const int startsPaused = starts;
  audio.setCurrentTime(1.0);
  assert(starts == startsPaused && near(audio.currentTime(), 1.0) && audio.paused());
  assert(audio.play() && near(lastFrom, 1.0));

  // Clamping while paused: below 0 is 0; past the end is the end, and ended.
  audio.pause();
  audio.setCurrentTime(-3);
  assert(audio.currentTime() == 0 && !audio.ended());
  audio.setCurrentTime(10);
  assert(near(audio.currentTime(), kLength) && audio.ended());
  audio.setCurrentTime(std::numeric_limits<double>::quiet_NaN());  // ignored
  assert(near(audio.currentTime(), kLength));
  assert(audio.play() && near(lastFrom, 0));  // ended -> restart

  // Seeking past the end while playing ends playback.
  const int stopsBefore = stops;
  audio.setCurrentTime(5);
  assert(stops == stopsBefore + 1 && audio.paused() && audio.ended() && near(audio.currentTime(), kLength));

  // One platform file player: a second element taking it freezes the first
  // at its position; pausing the first then does not stop the second.
  assert(audio.play() && near(lastFrom, 0));
  now = 2.25;
  HTMLAudioElement other(std::string("other.wav"));
  assert(other.play() && lastPath == "other.wav");
  assert(audio.paused() && !audio.ended() && near(audio.currentTime(), 0.25));
  now = 2.5;
  assert(near(audio.currentTime(), 0.25) && near(other.currentTime(), 0.25));
  const int stopsShared = stops;
  audio.pause();
  assert(stops == stopsShared && !other.paused());
  assert(audio.play() && near(lastFrom, 0.25) && other.paused() && near(other.currentTime(), 0.25));

  // A dropped element keeps sounding (fire-and-forget `new Audio(src).play()`).
  const int stopsDrop = stops;
  { HTMLAudioElement fire(std::string("clip.wav")); assert(fire.play()); }
  assert(stops == stopsDrop && playing);

  // A new src starts over at 0 and stops the old file.
  assert(audio.play());
  now = 2.75;
  audio.setSrc("other.wav");
  assert(audio.paused() && audio.currentTime() == 0 && !audio.ended());

  // A missing file: play() fails, duration is NaN.
  HTMLAudioElement missing(std::string("missing.wav"));
  assert(!missing.play() && missing.paused() && std::isnan(missing.duration()) && missing.currentTime() == 0);

  std::puts("html audio file: ok");
  return 0;
}
