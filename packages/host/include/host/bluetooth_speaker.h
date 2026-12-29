#pragma once
#include "platform/bluetooth_speaker.h"
#include <algorithm>
#include <cmath>
namespace gea::host {
struct BluetoothSpeakerFacade {
  using Speaker = gea::platform::bluetooth_speaker::Speaker;
  using Command = gea::platform::bluetooth_speaker::Command;
  using Text = gea::platform::bluetooth_speaker::Text;
  bool available() const { return Speaker::available(); }
  bool start(const std::string &name) const { return Speaker::start(name); }
  void stop() const { Speaker::stop(); }
  bool isRunning() const { return Speaker::status().running; }
  bool connected() const { return Speaker::status().connected; }
  bool playing() const { return Speaker::status().playing; }
  double volume() const { return Speaker::status().volume; }
  double seq() const { return Speaker::status().sequence; }
  void setVolume(double percent) const {
    if (std::isfinite(percent))
      Speaker::setVolume(static_cast<int>(std::lround(std::clamp(percent, 0.0, 100.0))));
  }
  std::string device() const { return Speaker::text(Text::Device); }
  std::string title() const { return Speaker::text(Text::Title); }
  std::string artist() const { return Speaker::text(Text::Artist); }
  std::string album() const { return Speaker::text(Text::Album); }
  bool play() const { return Speaker::command(Command::Play); }
  bool pause() const { return Speaker::command(Command::Pause); }
  bool next() const { return Speaker::command(Command::Next); }
  bool previous() const { return Speaker::command(Command::Previous); }
};
inline constexpr BluetoothSpeakerFacade BluetoothSpeaker{};
} // namespace gea::host
