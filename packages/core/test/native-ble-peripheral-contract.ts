// The peripheral data channel (bluetooth.peripheral.channel) compiled by
// geatsc down to the native host calls: send() takes the bytes as a
// Uint8Array and read() hands them back as one, through both exports and from
// a store method, and open() takes its { security } options. The harness has no radio (native_host_backends.cpp), so
// every call answers "absent".
import { BLE, bluetooth, Store } from '@geastack/core'

const SERVICE = '06A90D01-EC4F-475D-A5B7-72DD7862672E'
const NOTIFY = '06A90D02-EC4F-475D-A5B7-72DD7862672E'
const WRITE = '06A90D03-EC4F-475D-A5B7-72DD7862672E'

console.log('open ' + String(BLE.peripheral.channel.open(SERVICE, NOTIFY, WRITE, { security: 'open' })))
console.log('open encrypted ' + String(bluetooth.peripheral.channel.open(SERVICE, NOTIFY, WRITE, { security: 'encrypted' })))
console.log('open authenticated ' + String(BLE.peripheral.channel.open(SERVICE, NOTIFY, WRITE, { security: 'authenticated' })))
console.log('bound ' + String(bluetooth.peripheral.channel.bound()))
console.log('send ' + String(BLE.peripheral.channel.send(new Uint8Array([1, 2, 3]))))
const bytes: Uint8Array = bluetooth.peripheral.channel.read()
console.log('read ' + String(bytes.length))
bluetooth.peripheral.channel.close()
console.log('closed')

class Link extends Store {
  last: Uint8Array = new Uint8Array(0)
  sent = false

  push(data: Uint8Array): void {
    this.sent = bluetooth.peripheral.channel.send(data)
  }

  pull(): number {
    this.last = BLE.peripheral.channel.read()
    return this.last.length
  }
}

const link = new Link()
link.push(new Uint8Array([4, 5]))
console.log('store send ' + String(link.sent))
console.log('store read ' + String(link.pull()))
