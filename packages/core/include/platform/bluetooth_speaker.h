#pragma once
#include <string>

namespace gea::platform::bluetooth_speaker {
enum class Command { Play, Pause, Next, Previous };
enum class Text { Device, Title, Artist, Album };
struct Status {
  bool running = false;
  bool connected = false;
  bool playing = false;
  int volume = 0;
  // Counts every change to anything above and to the texts.
  unsigned sequence = 0;
};
} // namespace gea::platform::bluetooth_speaker

// A Classic Bluetooth loudspeaker (BluetoothSpeaker in @geastack/core). Weak: a
// chip without Classic Bluetooth, or an app that never asks, links none of it.
extern "C" {
bool gea_bluetooth_speaker_start(const std::string &name) __attribute__((weak));
void gea_bluetooth_speaker_stop() __attribute__((weak));
void gea_bluetooth_speaker_status(gea::platform::bluetooth_speaker::Status *) __attribute__((weak));
void gea_bluetooth_speaker_text(gea::platform::bluetooth_speaker::Text, std::string *) __attribute__((weak));
bool gea_bluetooth_speaker_command(gea::platform::bluetooth_speaker::Command) __attribute__((weak));
void gea_bluetooth_speaker_set_volume(int percent) __attribute__((weak));
}

namespace gea::platform::bluetooth_speaker {
class Speaker {
public:
  static bool available() { return gea_bluetooth_speaker_start != nullptr; }
  static bool start(const std::string &name) {
    return gea_bluetooth_speaker_start && gea_bluetooth_speaker_start(name);
  }
  static void stop() {
    if (gea_bluetooth_speaker_stop)
      gea_bluetooth_speaker_stop();
  }
  static Status status() {
    Status status;
    if (gea_bluetooth_speaker_status)
      gea_bluetooth_speaker_status(&status);
    return status;
  }
  static std::string text(Text which) {
    std::string text;
    if (gea_bluetooth_speaker_text)
      gea_bluetooth_speaker_text(which, &text);
    return text;
  }
  static bool command(Command command) {
    return gea_bluetooth_speaker_command && gea_bluetooth_speaker_command(command);
  }
  static void setVolume(int percent) {
    if (gea_bluetooth_speaker_set_volume)
      gea_bluetooth_speaker_set_volume(percent);
  }
};
} // namespace gea::platform::bluetooth_speaker
