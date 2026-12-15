// The peripheral data channel (bluetooth.peripheral.channel) compiled by
// geatsc down to the native host calls: send() takes the bytes as a
// Uint8Array and read() hands them back as one, through both exports and from
// a store method. The harness has no radio (native_host_backends.cpp), so
// every call answers "absent".
import { BLE, bluetooth, Store } from '@geastack/core'

const SERVICE = '27D09841-A3F5-4D15-8738-7FED1E796131'
const NOTIFY = '27D09842-A3F5-4D15-8738-7FED1E796131'
const WRITE = '27D09843-A3F5-4D15-8738-7FED1E796131'

console.log('open ' + String(BLE.peripheral.channel.open(SERVICE, NOTIFY, WRITE)))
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
