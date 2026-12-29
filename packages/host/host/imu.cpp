// SPDX-License-Identifier: Apache-2.0
#include "imu.h"
#include "gea/embedded-host.h"

namespace gea::platform::sensors {

__attribute__((weak)) bool attitude(double &, double &, double &, double &) { return false; }

}  // namespace gea::platform::sensors

namespace gea::framework::sensors {

namespace {

struct Attitude {
  double w = 0, x = 0, y = 0, z = 0;
};

Attitude currentAttitude() {
  Attitude q;
  if (!gea::platform::sensors::attitude(q.w, q.x, q.y, q.z)) return Attitude{};
  return q;
}

}  // namespace

double AccelerometerBackend::attitudeX() { return currentAttitude().x; }
double AccelerometerBackend::attitudeY() { return currentAttitude().y; }
double AccelerometerBackend::attitudeZ() { return currentAttitude().z; }
double AccelerometerBackend::attitudeW() { return currentAttitude().w; }

void AccelerometerBackend::init() {
  gea::platform::sensors::Accelerometer::init();
}

void AccelerometerBackend::close() {
  gea::platform::sensors::Accelerometer::close();
}

void AccelerometerBackend::calibrateBias() {
  gea::platform::sensors::Accelerometer::calibrateBias();
}

double AccelerometerBackend::tiltX() {
  return static_cast<double>(gea::platform::sensors::Accelerometer::tiltX());
}

double AccelerometerBackend::tiltY() {
  return static_cast<double>(gea::platform::sensors::Accelerometer::tiltY());
}

double AccelerometerBackend::accelerationX() {
  return gea::platform::sensors::Accelerometer::accelerationX();
}

double AccelerometerBackend::accelerationY() {
  return gea::platform::sensors::Accelerometer::accelerationY();
}

double AccelerometerBackend::accelerationZ() {
  return gea::platform::sensors::Accelerometer::accelerationZ();
}

double AccelerometerBackend::gyroscopeX() {
  return gea::platform::sensors::Accelerometer::gyroscopeX();
}

double AccelerometerBackend::gyroscopeY() {
  return gea::platform::sensors::Accelerometer::gyroscopeY();
}

double AccelerometerBackend::gyroscopeZ() {
  return gea::platform::sensors::Accelerometer::gyroscopeZ();
}

}  // namespace gea::framework::sensors
