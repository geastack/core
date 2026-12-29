// SPDX-License-Identifier: Apache-2.0
// CoreBluetooth backend for the generic GATT central (navigator.bluetooth.central,
// BluetoothCentralDriver in ble.h) on macOS and iOS. Everything runs on the main
// queue, where the Gea frame loop polls it: CoreBluetooth's delegate callbacks
// fill the scan list, the link states and the per-characteristic notification
// queues, and the app drains them each frame. Each link slot (select()) holds its
// own peripheral, so an app can stay connected to several at once.
//
// The CBCentralManager is created on first use, so only apps that touch the
// central ask for Bluetooth access. Such apps need NSBluetoothAlwaysUsageDescription
// in their Info.plist (macos.json `infoPlist`), or the system terminates them.
#if defined(__APPLE__)

#import <CoreBluetooth/CoreBluetooth.h>
#import <Foundation/Foundation.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "ble.h"

// GEA_BLE_TRACE=1 prints characteristics, writes and notifications to stderr.
static bool bleTrace() {
  static const bool on = std::getenv("GEA_BLE_TRACE") != nullptr;
  return on;
}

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

// One slot's connection (BLE.central.select picks the slot): its peripheral, what was
// discovered on it and the notifications waiting to be read. A peripheral is in at most one slot.
struct Link {
  CBPeripheral *peripheral = nil;
  NSArray<CBUUID *> *services = nil;
  std::size_t pendingServices = 0;
  std::string state = "idle";
  std::string error;
  std::map<std::string, CBCharacteristic *> characteristics;
  std::map<std::string, std::vector<std::uint8_t>> received;
  std::set<std::string> subscribed;
  /** Characteristics a write with response has gone through on, this connection. */
  std::set<std::string> acknowledged;
};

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

  /** Every slot ever selected; entries are never erased, so pointers to them stay good. */
  std::map<std::string, Link> _links;
  std::string _slot;
}

- (instancetype)init {
  if ((self = [super init])) {
    _peripherals = [NSMutableDictionary dictionary];
    _wantsScan = false;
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

- (void)select:(const char *)slot {
  _slot = slot ? slot : "";
}

- (Link &)current {
  return _links[_slot];
}

- (Link *)linkOf:(CBPeripheral *)peripheral {
  if (!peripheral) return nullptr;
  for (auto &entry : _links)
    if (entry.second.peripheral == peripheral) return &entry.second;
  return nullptr;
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

// Ends a link: the connection is cancelled (a no-op once it is gone) and the slot reads
// "closed" with the reason. Undrained notifications stay readable.
- (void)close:(Link &)link reason:(NSString *)reason {
  CBPeripheral *peripheral = link.peripheral;
  link.peripheral = nil;
  if (peripheral) {
    peripheral.delegate = nil;
    [_manager cancelPeripheralConnection:peripheral];
  }
  link.characteristics.clear();
  link.subscribed.clear();
  link.acknowledged.clear();
  link.pendingServices = 0;
  link.state = "closed";
  link.error = utf8(reason ?: @"disconnected");
}

- (void)centralManagerDidUpdateState:(CBCentralManager *)central {
  if (central.state == CBManagerStatePoweredOn) {
    [self resumeScan];
    return;
  }
  for (auto &entry : _links)
    if (entry.second.peripheral) [self close:entry.second reason:@"bluetooth is off"];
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
  Link &link = [self current];
  if (link.peripheral) [self close:link reason:@"replaced"];
  link.received.clear();
  link.error.clear();

  NSString *key = nsString(identifier);
  CBPeripheral *peripheral = _peripherals[key];
  if (!peripheral) {
    NSUUID *uuid = [[NSUUID alloc] initWithUUIDString:key];
    peripheral = uuid ? [_manager retrievePeripheralsWithIdentifiers:@[ uuid ]].firstObject : nil;
  }
  if (!peripheral) {
    link.state = "closed";
    link.error = "unknown peripheral";
    return;
  }
  // A peripheral lives in one slot: connecting it here takes it from wherever it was.
  if (Link *other = [self linkOf:peripheral]) [self close:*other reason:@"connected in another slot"];
  link.peripheral = peripheral;
  link.services = uuidsOf(servicesCsv);
  link.state = "connecting";
  peripheral.delegate = self;
  [_manager connectPeripheral:peripheral options:nil];
}

- (void)disconnect {
  Link &link = [self current];
  if (link.peripheral || link.state != "idle") [self close:link reason:@"disconnected"];
}

- (void)centralManager:(CBCentralManager *)central didConnectPeripheral:(CBPeripheral *)peripheral {
  Link *link = [self linkOf:peripheral];
  if (!link) return;
  link->state = "discovering";
  [peripheral discoverServices:link->services.count ? link->services : nil];
}

- (void)centralManager:(CBCentralManager *)central
    didFailToConnectPeripheral:(CBPeripheral *)peripheral
                         error:(NSError *)error {
  if (Link *link = [self linkOf:peripheral]) [self close:*link reason:error.localizedDescription ?: @"connection failed"];
}

- (void)centralManager:(CBCentralManager *)central
    didDisconnectPeripheral:(CBPeripheral *)peripheral
                      error:(NSError *)error {
  if (Link *link = [self linkOf:peripheral]) [self close:*link reason:error.localizedDescription ?: @"disconnected"];
}

- (void)peripheral:(CBPeripheral *)peripheral didDiscoverServices:(NSError *)error {
  Link *link = [self linkOf:peripheral];
  if (!link) return;
  if (error) {
    [self close:*link reason:error.localizedDescription];
    return;
  }
  for (CBUUID *wanted in link->services) {
    BOOL present = NO;
    for (CBService *service in peripheral.services) present = present || [service.UUID isEqual:wanted];
    if (!present) {
      [self close:*link reason:[@"service not found: " stringByAppendingString:wanted.UUIDString]];
      return;
    }
  }
  link->pendingServices = peripheral.services.count;
  if (link->pendingServices == 0) {
    link->state = "ready";
    return;
  }
  for (CBService *service in peripheral.services) [peripheral discoverCharacteristics:nil forService:service];
}

- (void)peripheral:(CBPeripheral *)peripheral
    didDiscoverCharacteristicsForService:(CBService *)service
                                   error:(NSError *)error {
  Link *link = [self linkOf:peripheral];
  if (!link) return;
  for (CBCharacteristic *characteristic in service.characteristics) {
    link->characteristics[slotKey(service.UUID, characteristic.UUID)] = characteristic;
    if (bleTrace())
      fprintf(stderr, "[ble] %s / %s properties 0x%lx\n", service.UUID.UUIDString.UTF8String,
              characteristic.UUID.UUIDString.UTF8String, (unsigned long)characteristic.properties);
  }
  if (link->pendingServices > 0 && --link->pendingServices == 0) link->state = "ready";
}

- (CBCharacteristic *)characteristic:(const char *)service of:(const char *)characteristic {
  CBUUID *serviceID = uuidOf(service);
  CBUUID *characteristicID = uuidOf(characteristic);
  if (!serviceID || !characteristicID) return nil;
  Link &link = [self current];
  auto found = link.characteristics.find(slotKey(serviceID, characteristicID));
  return found == link.characteristics.end() ? nil : found->second;
}

- (void)subscribe:(const char *)service characteristic:(const char *)characteristic {
  CBCharacteristic *target = [self characteristic:service of:characteristic];
  Link &link = [self current];
  if (target && link.peripheral) [link.peripheral setNotifyValue:YES forCharacteristic:target];
}

- (bool)subscribed:(const char *)service characteristic:(const char *)characteristic {
  CBCharacteristic *target = [self characteristic:service of:characteristic];
  return target && [self current].subscribed.count(slotKey(target.service.UUID, target.UUID)) > 0;
}

- (void)peripheral:(CBPeripheral *)peripheral
    didUpdateNotificationStateForCharacteristic:(CBCharacteristic *)characteristic
                                          error:(NSError *)error {
  Link *link = [self linkOf:peripheral];
  if (!link) return;
  const std::string key = slotKey(characteristic.service.UUID, characteristic.UUID);
  if (error || !characteristic.isNotifying) {
    if (error)
      fprintf(stderr, "[ble] notify on %s failed: %s\n", characteristic.UUID.UUIDString.UTF8String,
              error.localizedDescription.UTF8String);
    link->subscribed.erase(key);
    if (error) link->error = utf8(error.localizedDescription);
    return;
  }
  link->subscribed.insert(key);
}

// A write the peripheral refused (for example one that needs pairing first) only shows up here.
- (void)peripheral:(CBPeripheral *)peripheral
    didWriteValueForCharacteristic:(CBCharacteristic *)characteristic
                             error:(NSError *)error {
  if (bleTrace() && !error) fprintf(stderr, "[ble] write to %s acknowledged\n", characteristic.UUID.UUIDString.UTF8String);
  Link *link = [self linkOf:peripheral];
  if (!link) return;
  if (!error) {
    link->acknowledged.insert(slotKey(characteristic.service.UUID, characteristic.UUID));
    return;
  }
  fprintf(stderr, "[ble] write to %s failed: %s\n", characteristic.UUID.UUIDString.UTF8String,
          error.localizedDescription.UTF8String);
  // Refused for want of pairing: the system asked to pair once on this connection and the
  // peripheral said no, and it never asks again on the same one. Close the link, so the app
  // sees "not paired" instead of a ready link that drops every write, and its next connect
  // makes the system ask again (once the peripheral is in pairing mode, the prompt shows).
  if ([error.domain isEqualToString:CBATTErrorDomain] &&
      (error.code == CBATTErrorInsufficientAuthentication || error.code == CBATTErrorInsufficientEncryption))
    [self close:*link reason:@"not paired"];
}

- (void)peripheral:(CBPeripheral *)peripheral
    didUpdateValueForCharacteristic:(CBCharacteristic *)characteristic
                              error:(NSError *)error {
  if (bleTrace())
    fprintf(stderr, "[ble] notify %s %lu bytes%s\n", characteristic.UUID.UUIDString.UTF8String,
            (unsigned long)characteristic.value.length, error ? " (error)" : "");
  Link *link = [self linkOf:peripheral];
  if (!link || error || !characteristic.value.length) return;
  auto &queue = link->received[slotKey(characteristic.service.UUID, characteristic.UUID)];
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
  Link &link = [self current];
  CBPeripheral *peripheral = link.peripheral;
  if (!target || !peripheral || link.state != "ready" || length < 0) return false;
  BOOL quiet = (target.properties & CBCharacteristicPropertyWriteWithoutResponse) != 0;
  // A message too long for one write without response would arrive cut in pieces, and a peripheral
  // that reads each write as one message (the Limitless Pendant) drops them. A write with response
  // carries it whole, so it is used whenever the characteristic takes one.
  if (quiet && (target.properties & CBCharacteristicPropertyWrite) != 0 &&
      static_cast<NSUInteger>(length) > [peripheral maximumWriteValueLengthForType:CBCharacteristicWriteWithoutResponse])
    quiet = NO;
  // A write without response that the peripheral refuses (it wants pairing first, like the Limitless
  // Pendant) is dropped without a word, and nothing starts the pairing. So until a write with response
  // has gone through on this characteristic, writes ask for one: a refusal for want of encryption makes
  // macOS pair, and once one is acknowledged the link is good for writes without response.
  if (quiet && (target.properties & CBCharacteristicPropertyWrite) != 0 &&
      !link.acknowledged.count(slotKey(target.service.UUID, target.UUID)))
    quiet = NO;
  const CBCharacteristicWriteType type = quiet ? CBCharacteristicWriteWithoutResponse : CBCharacteristicWriteWithResponse;
  const NSUInteger chunk = MAX((NSUInteger)20, [peripheral maximumWriteValueLengthForType:type]);
  if (bleTrace())
    fprintf(stderr, "[ble] write %s %d bytes %s, chunk %lu\n", target.UUID.UUIDString.UTF8String, length,
            quiet ? "without response" : "with response", (unsigned long)chunk);
  const NSUInteger total = static_cast<NSUInteger>(length);
  for (NSUInteger offset = 0; offset < total; offset += chunk) {
    NSData *part = [NSData dataWithBytes:bytes + offset length:MIN(chunk, total - offset)];
    [peripheral writeValue:part forCharacteristic:target type:type];
  }
  return true;
}

- (std::vector<std::uint8_t>)read:(const char *)service characteristic:(const char *)characteristic {
  CBUUID *serviceID = uuidOf(service);
  CBUUID *characteristicID = uuidOf(characteristic);
  if (!serviceID || !characteristicID) return {};
  Link &link = [self current];
  auto found = link.received.find(slotKey(serviceID, characteristicID));
  if (found == link.received.end()) return {};
  std::vector<std::uint8_t> bytes = std::move(found->second);
  found->second.clear();
  return bytes;
}

- (void)requestRead:(const char *)service characteristic:(const char *)characteristic {
  CBCharacteristic *target = [self characteristic:service of:characteristic];
  Link &link = [self current];
  if (target && link.peripheral) [link.peripheral readValueForCharacteristic:target];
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
  void select(const char *slot) override { [central() select:slot]; }
  void connect(const char *id, const char *servicesCsv) override { [central() connect:id services:servicesCsv]; }
  const char *link() override { return instance_ ? [instance_ current].state.c_str() : "idle"; }
  const char *linkError() override { return instance_ ? [instance_ current].error.c_str() : ""; }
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
