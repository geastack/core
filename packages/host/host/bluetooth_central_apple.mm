// SPDX-License-Identifier: Apache-2.0
// CoreBluetooth backend for the generic GATT central (navigator.bluetooth.central,
// BluetoothCentralDriver in ble.h) on macOS and iOS. Everything runs on the main
// queue, where the Gea frame loop polls it: CoreBluetooth's delegate callbacks
// fill the scan list, the link state and the per-characteristic notification
// queues, and the app drains them each frame.
//
// The CBCentralManager is created on first use, so only apps that touch the
// central ask for Bluetooth access. Such apps need NSBluetoothAlwaysUsageDescription
// in their Info.plist (macos.json `infoPlist`), or the system terminates them.
#if defined(__APPLE__)

#import <CoreBluetooth/CoreBluetooth.h>
#import <Foundation/Foundation.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "ble.h"

__asm__(".linker_option \"-framework\", \"CoreBluetooth\"");

namespace {

struct ScanEntry {
  std::string id;
  std::string name;
  std::string services;
  int rssi = 0;
  std::vector<std::uint8_t> manufacturer;
};

std::string utf8(NSString *text) { return text ? std::string(text.UTF8String ?: "") : std::string(); }

NSString *nsString(const char *text) { return [NSString stringWithUTF8String:text ? text : ""] ?: @""; }

// "SERVICE/CHARACTERISTIC" in CoreBluetooth's canonical spelling, so "180f",
// "180F" and the full 128-bit form of a 16-bit UUID all name the same slot.
std::string slotKey(CBUUID *service, CBUUID *characteristic) {
  return utf8(service.UUIDString) + "/" + utf8(characteristic.UUIDString);
}

CBUUID *uuidOf(const char *text) {
  NSString *value = [nsString(text) stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
  if (value.length == 0) return nil;
  @try {
    return [CBUUID UUIDWithString:value];
  } @catch (NSException *) {
    return nil;
  }
}

NSArray<CBUUID *> *uuidsOf(const char *csv) {
  NSMutableArray<CBUUID *> *uuids = [NSMutableArray array];
  for (NSString *part in [nsString(csv) componentsSeparatedByString:@","]) {
    CBUUID *uuid = uuidOf(part.UTF8String);
    if (uuid) [uuids addObject:uuid];
  }
  return uuids;
}

}  // namespace

@interface GeaBluetoothCentral : NSObject <CBCentralManagerDelegate, CBPeripheralDelegate>
@end

@implementation GeaBluetoothCentral {
 @public
  CBCentralManager *_manager;
  NSMutableDictionary<NSString *, CBPeripheral *> *_peripherals;
  std::vector<ScanEntry> _scan;
  std::map<std::string, std::size_t> _scanIndex;
  NSArray<CBUUID *> *_scanServices;
  bool _wantsScan;

  CBPeripheral *_peripheral;
  NSArray<CBUUID *> *_linkServices;
  std::size_t _pendingServices;
  std::string _link;
  std::string _linkError;
  std::map<std::string, CBCharacteristic *> _characteristics;
  std::map<std::string, std::vector<std::uint8_t>> _received;
  std::set<std::string> _subscribed;
}

- (instancetype)init {
  if ((self = [super init])) {
    _peripherals = [NSMutableDictionary dictionary];
    _wantsScan = false;
    _pendingServices = 0;
    _link = "idle";
    _manager = [[CBCentralManager alloc] initWithDelegate:self queue:dispatch_get_main_queue()];
  }
  return self;
}

- (const char *)state {
  switch (_manager.state) {
    case CBManagerStatePoweredOn: return "on";
    case CBManagerStatePoweredOff: return "off";
    case CBManagerStateUnauthorized: return "unauthorized";
    case CBManagerStateUnsupported: return "unsupported";
    case CBManagerStateResetting: return "resetting";
    default: return "unknown";
  }
}

- (void)resumeScan {
  if (!_wantsScan || _manager.state != CBManagerStatePoweredOn) return;
  [_manager scanForPeripheralsWithServices:_scanServices.count ? _scanServices : nil
                                   options:@{CBCentralManagerScanOptionAllowDuplicatesKey : @YES}];
}

- (void)startScan:(const char *)servicesCsv {
  _scanServices = uuidsOf(servicesCsv);
  _wantsScan = true;
  [self resumeScan];
}

- (void)stopScan {
  _wantsScan = false;
  if (_manager.state == CBManagerStatePoweredOn) [_manager stopScan];
}

- (void)clearScan {
  _scan.clear();
  _scanIndex.clear();
}

- (void)centralManagerDidUpdateState:(CBCentralManager *)central {
  if (central.state == CBManagerStatePoweredOn) {
    [self resumeScan];
  } else if (_peripheral) {
    [self closed:@"bluetooth is off"];
  }
}

- (void)centralManager:(CBCentralManager *)central
    didDiscoverPeripheral:(CBPeripheral *)peripheral
        advertisementData:(NSDictionary<NSString *, id> *)data
                     RSSI:(NSNumber *)rssi {
  NSString *identifier = peripheral.identifier.UUIDString;
  _peripherals[identifier] = peripheral;
  const std::string id = utf8(identifier);
  auto found = _scanIndex.find(id);
  if (found == _scanIndex.end()) {
    if (_scan.size() >= 256) return;
    found = _scanIndex.emplace(id, _scan.size()).first;
    _scan.push_back(ScanEntry{id});
  }
  ScanEntry &entry = _scan[found->second];
  NSString *name = data[CBAdvertisementDataLocalNameKey] ?: peripheral.name;
  if (name.length) entry.name = utf8(name);
  if (rssi && rssi.intValue != 127) entry.rssi = rssi.intValue;
  NSArray<CBUUID *> *services = data[CBAdvertisementDataServiceUUIDsKey];
  if (services.count) {
    std::string joined;
    for (CBUUID *service in services) {
      if (!joined.empty()) joined += ",";
      joined += utf8(service.UUIDString);
    }
    entry.services = joined;
  }
  NSData *manufacturer = data[CBAdvertisementDataManufacturerDataKey];
  if (manufacturer.length) {
    const auto *bytes = static_cast<const std::uint8_t *>(manufacturer.bytes);
    entry.manufacturer.assign(bytes, bytes + manufacturer.length);
  }
}

- (void)connect:(const char *)identifier services:(const char *)servicesCsv {
  if (_peripheral) {
    _peripheral.delegate = nil;
    [_manager cancelPeripheralConnection:_peripheral];
    _peripheral = nil;
  }
  _characteristics.clear();
  _received.clear();
  _subscribed.clear();
  _linkError.clear();

  NSString *key = nsString(identifier);
  CBPeripheral *peripheral = _peripherals[key];
  if (!peripheral) {
    NSUUID *uuid = [[NSUUID alloc] initWithUUIDString:key];
    peripheral = uuid ? [_manager retrievePeripheralsWithIdentifiers:@[ uuid ]].firstObject : nil;
  }
  if (!peripheral) {
    _link = "closed";
    _linkError = "unknown peripheral";
    return;
  }
  _peripheral = peripheral;
  _linkServices = uuidsOf(servicesCsv);
  _link = "connecting";
  peripheral.delegate = self;
  [_manager connectPeripheral:peripheral options:nil];
}

- (void)closed:(NSString *)reason {
  _peripheral.delegate = nil;
  _peripheral = nil;
  _characteristics.clear();
  _subscribed.clear();
  _link = "closed";
  _linkError = utf8(reason ?: @"disconnected");
}

- (void)disconnect {
  if (_peripheral) [_manager cancelPeripheralConnection:_peripheral];
  if (_peripheral || _link != "idle") [self closed:@"disconnected"];
}

- (void)centralManager:(CBCentralManager *)central didConnectPeripheral:(CBPeripheral *)peripheral {
  if (peripheral != _peripheral) return;
  _link = "discovering";
  [peripheral discoverServices:_linkServices.count ? _linkServices : nil];
}

- (void)centralManager:(CBCentralManager *)central
    didFailToConnectPeripheral:(CBPeripheral *)peripheral
                         error:(NSError *)error {
  if (peripheral == _peripheral) [self closed:error.localizedDescription ?: @"connection failed"];
}

- (void)centralManager:(CBCentralManager *)central
    didDisconnectPeripheral:(CBPeripheral *)peripheral
                      error:(NSError *)error {
  if (peripheral == _peripheral) [self closed:error.localizedDescription ?: @"disconnected"];
}

- (void)peripheral:(CBPeripheral *)peripheral didDiscoverServices:(NSError *)error {
  if (peripheral != _peripheral) return;
  if (error) {
    [_manager cancelPeripheralConnection:peripheral];
    [self closed:error.localizedDescription];
    return;
  }
  for (CBUUID *wanted in _linkServices) {
    BOOL present = NO;
    for (CBService *service in peripheral.services) present = present || [service.UUID isEqual:wanted];
    if (!present) {
      [_manager cancelPeripheralConnection:peripheral];
      [self closed:[@"service not found: " stringByAppendingString:wanted.UUIDString]];
      return;
    }
  }
  _pendingServices = peripheral.services.count;
  if (_pendingServices == 0) {
    _link = "ready";
    return;
  }
  for (CBService *service in peripheral.services) [peripheral discoverCharacteristics:nil forService:service];
}

- (void)peripheral:(CBPeripheral *)peripheral
    didDiscoverCharacteristicsForService:(CBService *)service
                                   error:(NSError *)error {
  if (peripheral != _peripheral) return;
  for (CBCharacteristic *characteristic in service.characteristics) {
    _characteristics[slotKey(service.UUID, characteristic.UUID)] = characteristic;
  }
  if (_pendingServices > 0 && --_pendingServices == 0) _link = "ready";
}

- (CBCharacteristic *)characteristic:(const char *)service of:(const char *)characteristic {
  CBUUID *serviceID = uuidOf(service);
  CBUUID *characteristicID = uuidOf(characteristic);
  if (!serviceID || !characteristicID) return nil;
  auto found = _characteristics.find(slotKey(serviceID, characteristicID));
  return found == _characteristics.end() ? nil : found->second;
}

- (void)subscribe:(const char *)service characteristic:(const char *)characteristic {
  CBCharacteristic *target = [self characteristic:service of:characteristic];
  if (target && _peripheral) [_peripheral setNotifyValue:YES forCharacteristic:target];
}

- (bool)subscribed:(const char *)service characteristic:(const char *)characteristic {
  CBCharacteristic *target = [self characteristic:service of:characteristic];
  return target && _subscribed.count(slotKey(target.service.UUID, target.UUID)) > 0;
}

- (void)peripheral:(CBPeripheral *)peripheral
    didUpdateNotificationStateForCharacteristic:(CBCharacteristic *)characteristic
                                          error:(NSError *)error {
  if (peripheral != _peripheral) return;
  const std::string key = slotKey(characteristic.service.UUID, characteristic.UUID);
  if (error || !characteristic.isNotifying) {
    _subscribed.erase(key);
    if (error) _linkError = utf8(error.localizedDescription);
    return;
  }
  _subscribed.insert(key);
}

- (void)peripheral:(CBPeripheral *)peripheral
    didUpdateValueForCharacteristic:(CBCharacteristic *)characteristic
                              error:(NSError *)error {
  if (peripheral != _peripheral || error || !characteristic.value.length) return;
  auto &queue = _received[slotKey(characteristic.service.UUID, characteristic.UUID)];
  const auto *bytes = static_cast<const std::uint8_t *>(characteristic.value.bytes);
  // Bounded: an app that never drains a chatty characteristic loses the oldest bytes.
  constexpr std::size_t limit = 4 * 1024 * 1024;
  queue.insert(queue.end(), bytes, bytes + characteristic.value.length);
  if (queue.size() > limit) queue.erase(queue.begin(), queue.begin() + (queue.size() - limit));
}

- (bool)write:(const char *)service
    characteristic:(const char *)characteristic
             bytes:(const std::uint8_t *)bytes
            length:(int)length {
  CBCharacteristic *target = [self characteristic:service of:characteristic];
  if (!target || _link != "ready" || length < 0) return false;
  const BOOL quiet = (target.properties & CBCharacteristicPropertyWriteWithoutResponse) != 0;
  const CBCharacteristicWriteType type = quiet ? CBCharacteristicWriteWithoutResponse : CBCharacteristicWriteWithResponse;
  const NSUInteger chunk = MAX((NSUInteger)20, [_peripheral maximumWriteValueLengthForType:type]);
  const NSUInteger total = static_cast<NSUInteger>(length);
  for (NSUInteger offset = 0; offset < total; offset += chunk) {
    NSData *part = [NSData dataWithBytes:bytes + offset length:MIN(chunk, total - offset)];
    [_peripheral writeValue:part forCharacteristic:target type:type];
  }
  return true;
}

- (std::vector<std::uint8_t>)read:(const char *)service characteristic:(const char *)characteristic {
  CBUUID *serviceID = uuidOf(service);
  CBUUID *characteristicID = uuidOf(characteristic);
  if (!serviceID || !characteristicID) return {};
  auto found = _received.find(slotKey(serviceID, characteristicID));
  if (found == _received.end()) return {};
  std::vector<std::uint8_t> bytes = std::move(found->second);
  found->second.clear();
  return bytes;
}

- (void)requestRead:(const char *)service characteristic:(const char *)characteristic {
  CBCharacteristic *target = [self characteristic:service of:characteristic];
  if (target && _peripheral) [_peripheral readValueForCharacteristic:target];
}

@end

namespace gea::framework::bluetooth {
namespace {

class AppleBluetoothCentralDriver final : public BluetoothCentralDriver {
 public:
  const char *state() override { return [central() state]; }
  void startScan(const char *servicesCsv) override { [central() startScan:servicesCsv]; }
  void stopScan() override {
    if (instance_) [instance_ stopScan];
  }
  bool scanning() override { return instance_ && instance_->_wantsScan; }
  int scanCount() override { return instance_ ? static_cast<int>(instance_->_scan.size()) : 0; }
  const char *scanIdAt(int index) override { return entry(index) ? entry(index)->id.c_str() : ""; }
  const char *scanNameAt(int index) override { return entry(index) ? entry(index)->name.c_str() : ""; }
  int scanRssiAt(int index) override { return entry(index) ? entry(index)->rssi : 0; }
  const char *scanServicesAt(int index) override { return entry(index) ? entry(index)->services.c_str() : ""; }
  std::vector<std::uint8_t> scanManufacturerDataAt(int index) override {
    return entry(index) ? entry(index)->manufacturer : std::vector<std::uint8_t>{};
  }
  void clearScan() override {
    if (instance_) [instance_ clearScan];
  }
  void connect(const char *id, const char *servicesCsv) override { [central() connect:id services:servicesCsv]; }
  const char *link() override { return instance_ ? instance_->_link.c_str() : "idle"; }
  const char *linkError() override { return instance_ ? instance_->_linkError.c_str() : ""; }
  void subscribe(const char *service, const char *characteristic) override {
    if (instance_) [instance_ subscribe:service characteristic:characteristic];
  }
  bool subscribed(const char *service, const char *characteristic) override {
    return instance_ && [instance_ subscribed:service characteristic:characteristic];
  }
  bool write(const char *service, const char *characteristic, const std::uint8_t *bytes, int length) override {
    return instance_ && [instance_ write:service characteristic:characteristic bytes:bytes length:length];
  }
  std::vector<std::uint8_t> read(const char *service, const char *characteristic) override {
    return instance_ ? [instance_ read:service characteristic:characteristic] : std::vector<std::uint8_t>{};
  }
  void requestRead(const char *service, const char *characteristic) override {
    if (instance_) [instance_ requestRead:service characteristic:characteristic];
  }
  void disconnect() override {
    if (instance_) [instance_ disconnect];
  }

 private:
  GeaBluetoothCentral *central() {
    if (!instance_) instance_ = [[GeaBluetoothCentral alloc] init];
    return instance_;
  }
  const ScanEntry *entry(int index) const {
    if (!instance_ || index < 0 || static_cast<std::size_t>(index) >= instance_->_scan.size()) return nullptr;
    return &instance_->_scan[static_cast<std::size_t>(index)];
  }
  GeaBluetoothCentral *instance_ = nil;
};

AppleBluetoothCentralDriver &appleCentral() {
  static AppleBluetoothCentralDriver driver;
  return driver;
}

[[maybe_unused]] const bool installed = (BluetoothCentralDevice::setDriver(&appleCentral()), true);

}  // namespace
}  // namespace gea::framework::bluetooth

#endif
