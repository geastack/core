// wifi.configure() compiled by geatsc down to the native host calls, through
// each spelling of the controller. Without options it has to reach the plain
// configure, and with them join, with a default for every field left out.
import { WiFi, wifi } from '@geastack/core'
import type { WiFiConfigureOptions, WiFiController } from '@geastack/core'

// The controller without the wrapper of runtime/host.ts, declared as there.
declare const navigator: { wifi: WiFiController }

WiFi.configure('plain', 'pw')
navigator.wifi.configure('plain direct', 'pw')

wifi.configure('both', 'pw', { store: true, timeoutMs: 5000 })
WiFi.configure('store', 'pw', { store: true })
wifi.configure('timeout', 'pw', { timeoutMs: 1500 })
wifi.configure('empty', 'pw', {})
wifi.configure('zero', 'pw', { store: false, timeoutMs: 0 })
navigator.wifi.configure('direct', 'pw', { store: true })

const options: WiFiConfigureOptions = {}
options.timeoutMs = 2500
wifi.configure('variable', 'pw', options)
