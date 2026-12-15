#pragma once

#include <cstdint>
#include <vector>

namespace gea::framework::bluetooth {

// What a peripheral data channel requires of a link before a central may
// write to it or subscribe to its notifications (BLE security mode 1):
// Open: none. Encrypted: an encrypted link (level 2: any pairing, Just Works
// included). Authenticated: an encrypted link with authenticated (MITM-
// protected) pairing (level 3 or 4). Whether keys are kept across
// connections (bonding) is the driver's own choice.
enum class PeripheralChannelSecurity : std::uint8_t { Open, Encrypted, Authenticated };

class BluetoothHidDriver {
public:
	virtual ~BluetoothHidDriver() = default;

	virtual void preinit() = 0;
	virtual void init(const char *deviceName, std::uint16_t appearance, const char *macAddress = nullptr) = 0;
	virtual bool enabled() const = 0;
	virtual void setEnabled(bool enabled) = 0;
	virtual void startAdvertising() = 0;
	virtual void stopAdvertising() = 0;
	virtual bool connected() const = 0;
	virtual bool bound() const = 0;
	virtual std::uint8_t batteryLevel() const = 0;
	virtual const char *mac() = 0;
	virtual const char *deviceName() const = 0;
	virtual void keyTap(int hidCode) = 0;
	virtual void keyDown(int modifier, int hidCode) = 0;
	virtual void keyUp() = 0;
	virtual void mouseMove(int dx, int dy, int buttons, int wheel) = 0;
	virtual void mouseClick(int button) = 0;
	virtual void setBatteryLevel(std::uint8_t level) = 0;

	// BLE-MIDI (MIDI over GATT, service 03B80E5A-EDE8-4B33-A751-6CE34EC4C700).
	// Optional capability: drivers that do not implement it inherit these
	// no-ops, so the HID-only targets are unaffected. midiEnable() registers
	// the MIDI service in the GATT database (call before/independent of
	// init(); the driver folds it into its advertising data). midiSend()
	// transmits one already-framed BLE-MIDI packet (header + timestamp +
	// MIDI bytes) as a notification on the MIDI I/O characteristic.
	virtual void midiEnable() {}
	virtual bool midiBound() const { return false; }
	virtual void midiSend(const std::uint8_t *packet, int length)
	{
		(void)packet;
		(void)length;
	}

	// BLE-MIDI central role: scan for BLE-MIDI peripherals (WIDI adapters,
	// pedals), connect as a GATT client, and write framed packets to the
	// peer's MIDI I/O characteristic. One role is active at a time: starting
	// a scan stops advertising; a central link suppresses re-advertising.
	virtual void midiStartScan() {}
	virtual void midiStopScan() {}
	virtual bool midiScanning() const { return false; }
	virtual int midiScanCount() const { return 0; }
	virtual const char *midiScanNameAt(int index)
	{
		(void)index;
		return "";
	}
	virtual void midiConnect(int index) { (void)index; }
	virtual void midiDisconnect() {}

	// HID host role: the device acts as a BLE central hosting a remote HID
	// peripheral (a keyboard/macro pad such as the XPPen ACK05). Scan,
	// connect, subscribe to every input-report characteristic in the peer's
	// HID service, and queue the raw notification payloads for the app to
	// poll and decode. Optional capability with no-op defaults like MIDI.
	virtual void hidHostStartScan() {}
	virtual void hidHostStopScan() {}
	virtual bool hidHostScanning() const { return false; }
	virtual int hidHostScanCount() const { return 0; }
	virtual const char *hidHostScanNameAt(int index)
	{
		(void)index;
		return "";
	}
	virtual void hidHostConnect(int index) { (void)index; }
	virtual void hidHostDisconnect() {}
	virtual bool hidHostBound() const { return false; }
	// Raw input-report queue (oldest first). reportIdAt() is the report ID
	// the notification came from; bytes are the payload after the ID.
	virtual int hidHostReportCount() const { return 0; }
	virtual int hidHostReportIdAt(int index) const
	{
		(void)index;
		return 0;
	}
	virtual int hidHostReportLenAt(int index) const
	{
		(void)index;
		return 0;
	}
	virtual int hidHostReportByteAt(int index, int byteIndex) const
	{
		(void)index;
		(void)byteIndex;
		return 0;
	}
	virtual void hidHostClearReports() {}

	// Connection registry across every role this device holds at once.
	// kind: 0 = central peer connected TO us while we serve HID (a desktop
	// using us as keyboard/mouse), 1 = central peer on our MIDI service (a
	// DAW), 2 = HID peripheral WE host (the XPPen), 3 = BLE-MIDI peripheral
	// WE drive (the pedal/WIDI adapter).
	virtual int connectionCount() const { return 0; }
	virtual int connectionKindAt(int index) const
	{
		(void)index;
		return 0;
	}
	virtual const char *connectionNameAt(int index)
	{
		(void)index;
		return "";
	}

	// Config service (custom GATT, service A1E0F000-...). A Web Bluetooth
	// portal reads the app's config blob and writes a new one, gated by a
	// 4-digit pairing code shown on the device. Optional capability with
	// no-op defaults like MIDI/HID-host. configSetDocument() publishes the
	// blob the portal reads back; configPending*() expose a committed inbound
	// blob for the app to drain; the pairing trio drives the on-device
	// pairing overlay.
	virtual void configSetDocument(const std::uint8_t *bytes, int length)
	{
		(void)bytes;
		(void)length;
	}
	virtual int configPendingLength() const { return 0; }
	virtual int configPendingByteAt(int index) const
	{
		(void)index;
		return 0;
	}
	virtual void configConsumePending() {}
	virtual bool configPairing() const { return false; }
	virtual const char *configPairCode() { return ""; }
	virtual void configDismissPairing() {}

	// Device -> portal activity push. When a control fires on the device, the
	// app calls this with the control's index; a driver that hosts the config
	// service sends a CTRL notification (opcode 0xA0 + index) so a subscribed
	// portal can highlight the matching control live. No-op default.
	virtual void configPushActivity(int index) { (void)index; }

	// Peripheral data channel (navigator.bluetooth.peripheral.channel): one
	// GATT service of the app's own with two characteristics, for talking to a
	// companion (a Web Bluetooth page, a phone app) in its own byte format.
	// `notify` carries notifications from the device to every subscribed
	// central; `write` takes writes from peers (with or without response).
	// The app picks the security the link must have (see
	// PeripheralChannelSecurity), which the stack enforces on the write
	// characteristic and on the notify characteristic's subscriptions. Even
	// Encrypted lets any device in range pair (Just Works), so what a peer
	// writes stays untrusted input. Optional capability with no-op defaults like MIDI/config. Web Bluetooth
	// only defines the central role; this local GATT server is a Gea extension.
	//
	// peripheralChannelOpen() names the three 128-bit UUIDs and opens the
	// channel for the running app. Before Bluetooth starts, the service is
	// registered when it starts. Once it runs (BLE OTA at boot, or an earlier
	// app on this boot), a driver that can rebuilds its GATT table to add or
	// replace the service, which drops every link. Returns false, registering
	// nothing, when a UUID does not parse, the driver cannot enforce
	// `security`, or another channel (other UUIDs or security) is open; when
	// the service then cannot be added, the driver logs it and the channel
	// stays closed. The service UUID is advertised in the scan response while
	// it is open.
	virtual bool peripheralChannelOpen(const char *service, const char *notify, const char *write,
	                                   PeripheralChannelSecurity security)
	{
		(void)service;
		(void)notify;
		(void)write;
		(void)security;
		return false;
	}
	// Closes the channel: unread writes are dropped, the links of the peers
	// that used it are dropped, and until the next open() the service refuses
	// writes, sends nothing and is not advertised. The host calls it when a
	// program unloads (gea_host_bluetooth_release_program), so the next app on
	// this boot never sees the previous app's peers or their bytes.
	virtual void peripheralChannelClose() {}
	// True while the channel is open and at least one central is subscribed to
	// the notify characteristic.
	virtual bool peripheralChannelBound() const { return false; }
	// One notification to every subscriber. False, sending nothing, when the
	// channel is closed, nobody is subscribed, or the bytes do not fit
	// ATT_MTU - 3 on every subscriber's link.
	virtual bool peripheralChannelSend(const std::uint8_t *bytes, int length)
	{
		(void)bytes;
		(void)length;
		return false;
	}
	// Drains what peers wrote since the last call, back to back. The ESP32
	// driver keeps up to 256 bytes and 64 writes (a write is at most 256
	// bytes) and drops the oldest whole writes when full.
	virtual std::vector<std::uint8_t> peripheralChannelRead() { return {}; }
};

class BluetoothHidDevice {
public:
	static void setDriver(BluetoothHidDriver *driver);
	static BluetoothHidDriver *driver();

	void preinit() const;
	void init(const char *deviceName, std::uint16_t appearance, const char *macAddress = nullptr) const;
	bool enabled() const;
	void setEnabled(bool enabled) const;
	void startAdvertising() const;
	void stopAdvertising() const;
	bool connected() const;
	bool bound() const;
	std::uint8_t batteryLevel() const;
	const char *mac() const;
	const char *deviceName() const;
	void keyTap(int hidCode) const;
	void keyDown(int modifier, int hidCode) const;
	void keyUp() const;
	void mouseMove(int dx, int dy, int buttons, int wheel) const;
	void mouseClick(int button) const;
	void setBatteryLevel(std::uint8_t level) const;
	void midiEnable() const;
	bool midiBound() const;
	void midiSend(const std::uint8_t *packet, int length) const;
	void midiStartScan() const;
	void midiStopScan() const;
	bool midiScanning() const;
	int midiScanCount() const;
	const char *midiScanNameAt(int index) const;
	void midiConnect(int index) const;
	void midiDisconnect() const;
	void hidHostStartScan() const;
	void hidHostStopScan() const;
	bool hidHostScanning() const;
	int hidHostScanCount() const;
	const char *hidHostScanNameAt(int index) const;
	void hidHostConnect(int index) const;
	void hidHostDisconnect() const;
	bool hidHostBound() const;
	int hidHostReportCount() const;
	int hidHostReportIdAt(int index) const;
	int hidHostReportLenAt(int index) const;
	int hidHostReportByteAt(int index, int byteIndex) const;
	void hidHostClearReports() const;
	int connectionCount() const;
	int connectionKindAt(int index) const;
	const char *connectionNameAt(int index) const;
	void configSetDocument(const std::uint8_t *bytes, int length) const;
	int configPendingLength() const;
	int configPendingByteAt(int index) const;
	void configConsumePending() const;
	bool configPairing() const;
	const char *configPairCode() const;
	void configDismissPairing() const;
	void configPushActivity(int index) const;
	bool peripheralChannelOpen(const char *service, const char *notify, const char *write,
	                           PeripheralChannelSecurity security) const;
	void peripheralChannelClose() const;
	bool peripheralChannelBound() const;
	bool peripheralChannelSend(const std::uint8_t *bytes, int length) const;
	std::vector<std::uint8_t> peripheralChannelRead() const;
};

// Generic GATT central: this device connects to any BLE peripheral (a voice
// recorder, a sensor, a heart-rate strap) and talks to its services directly.
// Separate from the HID/MIDI driver so a platform can offer the central role
// alone (macOS/iOS via CoreBluetooth). The base class IS the unsupported
// driver: every capability is a no-op and state() reports "unsupported".
//
// Polled from the frame loop like the rest of the BLE surface:
//  - scan results are kept per peripheral (latest name/RSSI/adverts win);
//  - one peripheral link at a time; connect() discovers the given services and
//    all their characteristics, then link() reports "ready";
//  - notifications queue per characteristic until read() drains them.
class BluetoothCentralDriver {
public:
	virtual ~BluetoothCentralDriver() = default;

	// "on", "off", "unauthorized", "unsupported", "resetting" or "unknown".
	virtual const char *state() { return "unsupported"; }
	// Comma-separated service UUIDs to look for; empty scans for everything.
	virtual void startScan(const char *servicesCsv) { (void)servicesCsv; }
	virtual void stopScan() {}
	virtual bool scanning() { return false; }
	virtual int scanCount() { return 0; }
	virtual const char *scanIdAt(int index) { (void)index; return ""; }
	virtual const char *scanNameAt(int index) { (void)index; return ""; }
	virtual int scanRssiAt(int index) { (void)index; return 0; }
	// Comma-separated advertised service UUIDs.
	virtual const char *scanServicesAt(int index) { (void)index; return ""; }
	// Manufacturer-specific advertising data (company id first, little endian).
	virtual std::vector<std::uint8_t> scanManufacturerDataAt(int index) { (void)index; return {}; }
	virtual void clearScan() {}

	// Pick the link slot the link calls act on (connect, link, linkError, subscribe, subscribed, write, read, requestRead, disconnect). Each slot holds its own peripheral, so an app can stay connected to several at once; apps that never call it use the one default slot "".
	virtual void select(const char *slot) { (void)slot; }
	virtual void connect(const char *id, const char *servicesCsv) { (void)id; (void)servicesCsv; }
	// "idle", "connecting", "discovering", "ready" or "closed".
	virtual const char *link() { return "idle"; }
	// Why the last link closed, "" while it is up.
	virtual const char *linkError() { return ""; }
	virtual void subscribe(const char *service, const char *characteristic) { (void)service; (void)characteristic; }
	virtual bool subscribed(const char *service, const char *characteristic) { (void)service; (void)characteristic; return false; }
	// Writes are split into consecutive ATT writes when longer than one fits.
	virtual bool write(const char *service, const char *characteristic, const std::uint8_t *bytes, int length)
	{
		(void)service;
		(void)characteristic;
		(void)bytes;
		(void)length;
		return false;
	}
	// Drains the notifications (and read responses) received since the last call.
	virtual std::vector<std::uint8_t> read(const char *service, const char *characteristic)
	{
		(void)service;
		(void)characteristic;
		return {};
	}
	// Asks for the characteristic's current value; it arrives through read().
	virtual void requestRead(const char *service, const char *characteristic) { (void)service; (void)characteristic; }
	virtual void disconnect() {}
};

class BluetoothCentralDevice {
public:
	static void setDriver(BluetoothCentralDriver *driver);
	static BluetoothCentralDriver *driver();
};

class Bluetooth {
public:
	BluetoothHidDevice hid() const { return BluetoothHidDevice{}; }
	BluetoothCentralDriver &central() const { return *BluetoothCentralDevice::driver(); }
};

inline Bluetooth bluetooth() {
	return Bluetooth{};
}

}  // namespace gea::framework::bluetooth
