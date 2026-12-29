// Object URLs belong to the current native runtime. No file or network path is
// involved, and consumers may keep their own copy after the URL is revoked.
export interface ObjectURLData {
  readonly bytes: Uint8Array
  readonly type: string
}

const objects = new Map<string, ObjectURLData>()
let serial = 0

function snapshot(bytes: Uint8Array): Uint8Array {
  const copy = new Uint8Array(bytes.byteLength)
  copy.set(bytes)
  return copy
}

// Match the Blob constructor's printable ASCII restriction and MIME casing.
function blobType(type: string): string {
  for (let i = 0; i < type.length; i++) {
    const code = type.charCodeAt(i)
    if (code < 32 || code > 126) return ''
  }
  return type.toLowerCase()
}

/** Snapshot exactly the bytes in the supplied view, as new Blob([view]) does. */
export function createObjectURL(bytes: Uint8Array, type = ''): string {
  const url = 'blob:null/' + ++serial
  objects.set(url, { bytes: snapshot(bytes), type: blobType(type) })
  return url
}

/** Resolve a live URL to a separately writable buffer. */
export function resolveObjectURL(url: string): ObjectURLData | undefined {
  const object = objects.get(url)
  if (object === undefined) return undefined
  return { bytes: snapshot(object.bytes), type: object.type }
}

export function revokeObjectURL(url: string): void {
  objects.delete(url)
}
