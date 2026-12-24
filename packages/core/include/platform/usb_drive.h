#pragma once

// The board's memory card as a USB drive (UsbDrive in @geastack/core). Weak: a
// board without a USB device port and a card slot links none of these.
extern "C" {
bool gea_usb_drive_start() __attribute__((weak));
void gea_usb_drive_stop() __attribute__((weak));
bool gea_usb_drive_running() __attribute__((weak));
bool gea_usb_drive_connected() __attribute__((weak));
}

namespace gea::platform {
class UsbDrive {
public:
  static bool available() { return gea_usb_drive_start != nullptr; }
  static bool start() { return gea_usb_drive_start && gea_usb_drive_start(); }
  static void stop() {
    if (gea_usb_drive_stop)
      gea_usb_drive_stop();
  }
  static bool isRunning() {
    return gea_usb_drive_running && gea_usb_drive_running();
  }
  static bool connected() {
    return gea_usb_drive_connected && gea_usb_drive_connected();
  }
};
} // namespace gea::platform
