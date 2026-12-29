#pragma once

#include <stdint.h>

namespace gea::platform::sensors {

class Accelerometer {
public:
	static void init();
	static void close();
	static void calibrateBias();
	static int tiltX();
	static int tiltY();
	static double accelerationX();
	static double accelerationY();
	static double accelerationZ();
	static double gyroscopeX();
	static double gyroscopeY();
	static double gyroscopeZ();
	static void setWebTilt(int x, int y);
};

// Fused orientation of the device as a unit quaternion that turns device axes
// (the axes of acceleration and rotation rate) into world axes, world Z up.
// Platforms with sensor fusion define it and return true; the host's weak
// default returns false, and Accelerometer.attitude* then read 0.
bool attitude(double &w, double &x, double &y, double &z);

}  // namespace gea::platform::sensors
