// SPDX-License-Identifier: Apache-2.0
#include <cstdint>
#include <string>
#include <vector>

#include "ble.h"
#include "gea/embedded-host.h"

namespace gea::framework::bluetooth {

class HidValue {
 public:
  static int from(double value) {
    return static_cast<int>(value);
  }
};

void HidBackend::init(const std::string &device_name, double appearance, const std::string &mac_address) {
  const char *mac_address_ptr = mac_address.empty() ? nullptr : mac_address.c_str();
  bluetooth().hid().init(device_name.c_str(), static_cast<std::uint16_t>(appearance), mac_address_ptr);
}

bool HidBackend::enabled() {
  return bluetooth().hid().enabled();
}

void HidBackend::setEnabled(bool enabled) {
  bluetooth().hid().setEnabled(enabled);
}

void HidBackend::startAdvertising() {
  bluetooth().hid().startAdvertising();
}

void HidBackend::stopAdvertising() {
  bluetooth().hid().stopAdvertising();
}

bool HidBackend::connected() {
  return bluetooth().hid().connected();
}

bool HidBackend::bound() {
  return bluetooth().hid().bound();
}

double HidBackend::batteryLevel() {
  return static_cast<double>(bluetooth().hid().batteryLevel());
}

std::string HidBackend::mac() {
  const char *value = bluetooth().hid().mac();
  return value ? value : "";
}

std::string HidBackend::deviceName() {
  const char *value = bluetooth().hid().deviceName();
  return value ? value : "";
}

void HidBackend::keyTap(double hid_code) {
  bluetooth().hid().keyTap(HidValue::from(hid_code));
}

void HidBackend::keyDown(double modifier, double hid_code) {
  bluetooth().hid().keyDown(HidValue::from(modifier), HidValue::from(hid_code));
}

void HidBackend::keyUp() {
  bluetooth().hid().keyUp();
}

void HidBackend::mouseMove(double dx, double dy, double buttons, double wheel) {
  bluetooth().hid().mouseMove(
      HidValue::from(dx), HidValue::from(dy), HidValue::from(buttons), HidValue::from(wheel));
}

void HidBackend::mouseClick(double button) {
  bluetooth().hid().mouseClick(HidValue::from(button));
}

void HidBackend::midiEnable() {
  bluetooth().hid().midiEnable();
}

bool HidBackend::midiBound() {
  return bluetooth().hid().midiBound();
}

void HidBackend::midiSend(const std::vector<double> &bytes) {
  std::uint8_t packet[20];  // one BLE-MIDI packet, ATT_MTU(23)-3 notification payload
  int n = 0;
  for (double b : bytes) {
    if (n >= static_cast<int>(sizeof packet)) break;
    int v = static_cast<int>(b);
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    packet[n++] = static_cast<std::uint8_t>(v);
  }
  if (n > 0) bluetooth().hid().midiSend(packet, n);
}

void HidBackend::midiStartScan() {
  bluetooth().hid().midiStartScan();
}

void HidBackend::midiStopScan() {
  bluetooth().hid().midiStopScan();
}

bool HidBackend::midiScanning() {
  return bluetooth().hid().midiScanning();
}

double HidBackend::midiScanCount() {
  return static_cast<double>(bluetooth().hid().midiScanCount());
}

std::string HidBackend::midiScanNameAt(double index) {
  const char *value = bluetooth().hid().midiScanNameAt(HidValue::from(index));
  return value ? value : "";
}

void HidBackend::midiConnect(double index) {
  bluetooth().hid().midiConnect(HidValue::from(index));
}

void HidBackend::midiDisconnect() {
  bluetooth().hid().midiDisconnect();
}

void HidBackend::hidHostStartScan() {
  bluetooth().hid().hidHostStartScan();
}

void HidBackend::hidHostStopScan() {
  bluetooth().hid().hidHostStopScan();
}

bool HidBackend::hidHostScanning() {
  return bluetooth().hid().hidHostScanning();
}

double HidBackend::hidHostScanCount() {
  return static_cast<double>(bluetooth().hid().hidHostScanCount());
}

std::string HidBackend::hidHostScanNameAt(double index) {
  const char *value = bluetooth().hid().hidHostScanNameAt(HidValue::from(index));
  return value ? value : "";
}

void HidBackend::hidHostConnect(double index) {
  bluetooth().hid().hidHostConnect(HidValue::from(index));
}

void HidBackend::hidHostDisconnect() {
  bluetooth().hid().hidHostDisconnect();
}

bool HidBackend::hidHostBound() {
  return bluetooth().hid().hidHostBound();
}

double HidBackend::hidHostReportCount() {
  return static_cast<double>(bluetooth().hid().hidHostReportCount());
}

double HidBackend::hidHostReportIdAt(double index) {
  return static_cast<double>(bluetooth().hid().hidHostReportIdAt(HidValue::from(index)));
}

double HidBackend::hidHostReportLenAt(double index) {
  return static_cast<double>(bluetooth().hid().hidHostReportLenAt(HidValue::from(index)));
}

double HidBackend::hidHostReportByteAt(double index, double byteIndex) {
  return static_cast<double>(bluetooth().hid().hidHostReportByteAt(HidValue::from(index), HidValue::from(byteIndex)));
}

void HidBackend::hidHostClearReports() {
  bluetooth().hid().hidHostClearReports();
}

double HidBackend::connectionCount() {
  return static_cast<double>(bluetooth().hid().connectionCount());
}

double HidBackend::connectionKindAt(double index) {
  return static_cast<double>(bluetooth().hid().connectionKindAt(HidValue::from(index)));
}

std::string HidBackend::connectionNameAt(double index) {
  const char *value = bluetooth().hid().connectionNameAt(HidValue::from(index));
  return value ? value : "";
}

void HidBackend::configSetDocument(const std::vector<double> &bytes) {
  std::vector<std::uint8_t> buffer;
  buffer.reserve(bytes.size());
  for (double b : bytes) {
    int v = static_cast<int>(b);
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    buffer.push_back(static_cast<std::uint8_t>(v));
  }
  bluetooth().hid().configSetDocument(buffer.data(), static_cast<int>(buffer.size()));
}

double HidBackend::configPendingLength() {
  return static_cast<double>(bluetooth().hid().configPendingLength());
}

double HidBackend::configPendingByteAt(double index) {
  return static_cast<double>(bluetooth().hid().configPendingByteAt(HidValue::from(index)));
}

void HidBackend::configConsumePending() {
  bluetooth().hid().configConsumePending();
}

bool HidBackend::configPairing() {
  return bluetooth().hid().configPairing();
}

std::string HidBackend::configPairCode() {
  const char *value = bluetooth().hid().configPairCode();
  return value ? value : "";
}

void HidBackend::configDismissPairing() {
  bluetooth().hid().configDismissPairing();
}

void HidBackend::configPushActivity(double index) {
  bluetooth().hid().configPushActivity(HidValue::from(index));
}

// Peripheral data channel (navigator.bluetooth.peripheral.channel).
bool HidBackend::peripheralChannelOpen(const std::string &service, const std::string &notify, const std::string &write,
                                       const std::string &security) {
  PeripheralChannelSecurity level;
  if (security == "open") level = PeripheralChannelSecurity::Open;
  else if (security == "encrypted") level = PeripheralChannelSecurity::Encrypted;
  else if (security == "authenticated") level = PeripheralChannelSecurity::Authenticated;
  else return false;
  return bluetooth().hid().peripheralChannelOpen(service.c_str(), notify.c_str(), write.c_str(), level);
}

void HidBackend::peripheralChannelClose() {
  bluetooth().hid().peripheralChannelClose();
}

bool HidBackend::peripheralChannelBound() {
  return bluetooth().hid().peripheralChannelBound();
}

bool HidBackend::peripheralChannelSend(const std::vector<std::uint8_t> &bytes) {
  return bluetooth().hid().peripheralChannelSend(bytes.data(), static_cast<int>(bytes.size()));
}

std::vector<std::uint8_t> HidBackend::peripheralChannelRead() {
  return bluetooth().hid().peripheralChannelRead();
}

// Generic GATT central (navigator.bluetooth.central).
namespace {
std::string text(const char *value) { return value ? value : ""; }
}  // namespace

std::string CentralBackend::state() { return text(bluetooth().central().state()); }
void CentralBackend::startScan(const std::string &services) { bluetooth().central().startScan(services.c_str()); }
void CentralBackend::stopScan() { bluetooth().central().stopScan(); }
bool CentralBackend::scanning() { return bluetooth().central().scanning(); }
double CentralBackend::scanCount() { return bluetooth().central().scanCount(); }
std::string CentralBackend::scanIdAt(double index) { return text(bluetooth().central().scanIdAt(HidValue::from(index))); }
std::string CentralBackend::scanNameAt(double index) { return text(bluetooth().central().scanNameAt(HidValue::from(index))); }
double CentralBackend::scanRssiAt(double index) { return bluetooth().central().scanRssiAt(HidValue::from(index)); }
std::string CentralBackend::scanServicesAt(double index) {
  return text(bluetooth().central().scanServicesAt(HidValue::from(index)));
}
std::vector<std::uint8_t> CentralBackend::scanManufacturerDataAt(double index) {
  return bluetooth().central().scanManufacturerDataAt(HidValue::from(index));
}
void CentralBackend::clearScan() { bluetooth().central().clearScan(); }
void CentralBackend::select(const std::string &slot) { bluetooth().central().select(slot.c_str()); }
void CentralBackend::connect(const std::string &id, const std::string &services) {
  bluetooth().central().connect(id.c_str(), services.c_str());
}
std::string CentralBackend::link() { return text(bluetooth().central().link()); }
std::string CentralBackend::linkError() { return text(bluetooth().central().linkError()); }
void CentralBackend::subscribe(const std::string &service, const std::string &characteristic) {
  bluetooth().central().subscribe(service.c_str(), characteristic.c_str());
}
bool CentralBackend::subscribed(const std::string &service, const std::string &characteristic) {
  return bluetooth().central().subscribed(service.c_str(), characteristic.c_str());
}
bool CentralBackend::write(const std::string &service, const std::string &characteristic,
                           const std::vector<std::uint8_t> &bytes) {
  return bluetooth().central().write(service.c_str(), characteristic.c_str(), bytes.data(),
                                     static_cast<int>(bytes.size()));
}
std::vector<std::uint8_t> CentralBackend::read(const std::string &service, const std::string &characteristic) {
  return bluetooth().central().read(service.c_str(), characteristic.c_str());
}
void CentralBackend::requestRead(const std::string &service, const std::string &characteristic) {
  bluetooth().central().requestRead(service.c_str(), characteristic.c_str());
}
void CentralBackend::disconnect() { bluetooth().central().disconnect(); }

}  // namespace gea::framework::bluetooth

// For the program host to call when it switches a program out, next to
// gea_host_media_release_program and gea_host_workers_release_program: the
// departing app's peripheral data channel closes, so the next app inherits
// neither its peers nor their unread bytes.
extern "C" void gea_host_bluetooth_release_program() {
  gea::framework::bluetooth::HidBackend::peripheralChannelClose();
}
