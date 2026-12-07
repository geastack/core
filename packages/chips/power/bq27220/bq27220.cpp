#include "power/bq27220/bq27220.h"

namespace gea::chips::bq27220 {

namespace {

// Standard commands (BQ27220 technical reference manual, section 2).
constexpr std::uint8_t kVoltage = 0x08;
constexpr std::uint8_t kCurrent = 0x0C;
constexpr std::uint8_t kStateOfCharge = 0x2C;

}  // namespace

FuelGauge::FuelGauge(WordBus &bus) : bus_(bus) {}

bool FuelGauge::present() {
	std::uint16_t millivolts = 0;
	return voltageMv(millivolts);
}

int FuelGauge::batteryPercent() {
	std::uint16_t value = 0;
	if (!bus_.readWord(kStateOfCharge, value)) return -1;
	return value > 100 ? 100 : static_cast<int>(value);
}

bool FuelGauge::charging() {
	std::uint16_t value = 0;
	if (!bus_.readWord(kCurrent, value)) return false;
	return static_cast<std::int16_t>(value) > 0;
}

bool FuelGauge::voltageMv(std::uint16_t &millivolts) {
	return bus_.readWord(kVoltage, millivolts);
}

}  // namespace gea::chips::bq27220
