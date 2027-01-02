// A small byte store for secrets: tokens, keys, anything an app would not put
// in localStorage. On ESP32 it is its own NVS namespace, which NVS encryption
// covers when the app turns it on (see the core README); encrypted() says
// whether it is. Other targets keep it in memory for as long as the app runs,
// and encrypted() is false there.
//
// Keys are 1-15 printable ASCII characters, so that a character is one byte (NVS
// takes 15); any other key throws a RangeError. get() is null only when nothing
// is stored under the key: an empty value stays apart from a missing one, and a
// value that could not be read throws, so an app never replaces a key or token
// it still has.

declare const __gea_SecureStore: {
  get(key: string): Uint8Array | null
  set(key: string, value: Uint8Array): boolean
  remove(key: string): boolean
  clear(): boolean
  encrypted(): boolean
}

// The same rule as secure_store::validKey() in host/secure_store.h.
function checkKey(key: string): void {
  let valid = key.length > 0 && key.length <= 15
  for (let i = 0; i < key.length; i++) {
    const code = key.charCodeAt(i)
    if (code < 32 || code > 126) valid = false
  }
  if (!valid) throw new RangeError('SecureStore keys are 1-15 printable ASCII characters')
}

// The browser runtime has no native store; it keeps entries for the page's life.
const memoryKeys: string[] = []
const memoryValues: Uint8Array[] = []

function memoryIndex(key: string): number {
  for (let i = 0; i < memoryKeys.length; i++) if (memoryKeys[i] === key) return i
  return -1
}

export class SecureStore {
  /** Null when nothing is stored under the key. Throws an Error when the value could not be read. */
  static get(key: string): Uint8Array | null {
    checkKey(key)
    if (typeof __gea_SecureStore === 'undefined') {
      const index = memoryIndex(key)
      return index < 0 ? null : memoryValues[index].slice()
    }
    return __gea_SecureStore.get(key)
  }

  /** False when the value could not be stored (the store is full or unavailable). */
  static set(key: string, value: Uint8Array): boolean {
    checkKey(key)
    if (typeof __gea_SecureStore === 'undefined') {
      const index = memoryIndex(key)
      if (index < 0) {
        memoryKeys.push(key)
        memoryValues.push(value.slice())
      } else {
        memoryValues[index] = value.slice()
      }
      return true
    }
    return __gea_SecureStore.set(key, value)
  }

  /** True when the key is gone afterwards, whether or not it was set. */
  static remove(key: string): boolean {
    checkKey(key)
    if (typeof __gea_SecureStore === 'undefined') {
      const index = memoryIndex(key)
      if (index >= 0) {
        memoryKeys.splice(index, 1)
        memoryValues.splice(index, 1)
      }
      return true
    }
    return __gea_SecureStore.remove(key)
  }

  static clear(): boolean {
    if (typeof __gea_SecureStore === 'undefined') {
      memoryKeys.splice(0, memoryKeys.length)
      memoryValues.splice(0, memoryValues.length)
      return true
    }
    return __gea_SecureStore.clear()
  }

  /** Whether the store is encrypted at rest: on ESP32 with NVS encryption on. */
  static encrypted(): boolean {
    return typeof __gea_SecureStore !== 'undefined' && __gea_SecureStore.encrypted()
  }
}
