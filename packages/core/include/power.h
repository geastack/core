#pragma once

namespace gea::platform::power {

class Power {
public:
	static bool init();
	static int batteryPercent();
	static bool charging();
	static bool vibrate(double durationMs, int strength);
	// True on a board with a vibration motor (vibrate() can do something).
	static bool canVibrate();
};

}  // namespace gea::platform::power
