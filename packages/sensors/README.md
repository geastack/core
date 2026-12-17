# @geastack/sensors

This package, including the board adapters and BME280 driver, is licensed under
[GPL-3.0-only](LICENSE). The generic polling base, options and reading types
are available separately from Apache-2.0 Core.

Requires `@geastack/core` 0.1.98 or later in the 0.1 series for I2C and PollingSensor. Existing apps can keep importing
the singleton controllers from Core. Import the classes here for managed polling.
Avoid closing a Core controller directly while an adapter owns it.

```ts
import { Accelerometer, Magnetometer, BME280 } from '@geastack/sensors'

const motion = new Accelerometer()
const stop = motion.onChange(m => console.log(m.z), 100)
setTimeout(() => {
  stop()
  motion.close()
}, 5000)

const field = new Magnetometer({ index: 0 })
try { console.log(field.sample().x) } finally { field.close() }
```

The simple API delivers a fresh reading each interval, including unchanged values.
One polling subscription per instance is active at a time. Calling onChange
replaces it and returns an idempotent unsubscribe function. The default period
is 100 ms for motion and field, 1000 ms for weather.

```ts
const weather = new BME280({
  onSample() {
    const s = weather.sample()
    console.log(s.thermometer.temperature, s.barometer.pressure, s.hygrometer.humidity)
  },
  onError() { weather.close() }
})
weather.configure({ intervalMs: 2000 })
```

Following [ECMA-419 sections 13–14](https://419.ecma-international.org/),
sample() creates mutable objects with these fields.

| Class | read() | sample() | Units |
| --- | --- | --- | --- |
| Accelerometer | x, y, z, gyroscopeX/Y/Z | accelerometer and gyroscope, each with x, y, z | m/s² and rad/s |
| Magnetometer | x, y, z | x, y, z | µT |
| BME280 | temperature, pressure, humidity | thermometer.temperature, barometer.pressure, hygrometer.humidity | °C, Pa, % RH |

Humidity follows the percentage convention in §14.9 (0–100). Annex A.12.8
lists a conflicting 0–1 range. The IMU uses the board controller, which can
return zeros on platforms without motion hardware. Magnetic index defaults to 0.

onSample is a periodic notification (1000 ms by default). configure changes
its software timer and reinstates it after onChange. It does not change chip
sample rates. Constructor failures throw. A failed transfer, missing conversion
or saturated magnetic axis stops polling and calls onError once. Synchronous
reads also throw. Close the instance and construct another to retry. close()
is idempotent and stops polling.

The [Bosch BME280](https://www.bosch-sensortec.com/media/boschsensortec/downloads/datasheets/bst-bme280-ds002.pdf)
uses the board I²C pins at 100 kHz and address 0x76. Pass address: 0x77 for
alternate wiring, or supply both data and clock pin numbers and optional hz.
Allow 20 ms before the first read for the initial 1× normal-mode conversion.
Use one instance per chip. Closing it requests sleep and releases the bus.

Run npm test with Node 24+ in this package. The sibling examples workspace
contains apps/sensors. Install workspace dependencies with the local Core
checkout alongside examples, then run `gea build --board amoled --app sensors`
from examples with the workspace toolchain.
