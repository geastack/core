#pragma once

#include <cstdint>

namespace gea::chips::bq27220 {

inline constexpr std::uint8_t kI2cAddress = 0x55;
inline constexpr std::uint32_t kI2cFrequencyHz = 400000;

// The gauge's standard commands each answer a little-endian 16-bit word.
class WordBus {
public:
	virtual ~WordBus() = default;
	virtual bool readWord(std::uint8_t command, std::uint16_t &value) = 0;
};

// A TI BQ27220 single-cell fuel gauge. It runs from the cell itself, so with no
// battery fitted it does not answer at all -- which is how "no battery" reads.
class FuelGauge {
public:
	explicit FuelGauge(WordBus &bus);

	// True once the gauge answers.
	bool present();
	// 0..100, or -1 when no cell is fitted (the gauge is silent).
	int batteryPercent();
	// Current flowing into the cell. The gauge reports signed milliamps,
	// positive while charging.
	bool charging();
	bool voltageMv(std::uint16_t &millivolts);

private:
	WordBus &bus_;
};

}  // namespace gea::chips::bq27220
