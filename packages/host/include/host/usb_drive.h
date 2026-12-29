#pragma once
#include "platform/usb_drive.h"
namespace gea::host {
struct UsbDriveFacade {
  bool available() const { return gea::platform::UsbDrive::available(); }
  bool start() const { return gea::platform::UsbDrive::start(); }
  void stop() const { gea::platform::UsbDrive::stop(); }
  bool isRunning() const { return gea::platform::UsbDrive::isRunning(); }
  bool connected() const { return gea::platform::UsbDrive::connected(); }
};
inline constexpr UsbDriveFacade UsbDrive{};
} // namespace gea::host
