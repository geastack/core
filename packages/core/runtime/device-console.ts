// Commands an app adds to the board's device console: the `GEADEV` line
// console a computer reaches over the USB serial port (devctl on ESP32). A
// request `GEADEV <VERB> <args>` runs the verb's handler on the app thread; the
// handler answers once, now or later, with one line in devctl's own format:
//
//   GEADEV:OK <VERB> key=value ...
//   GEADEV:ERR <VERB> <code> key=value ...
//
// The console never waits for the app: a request is queued and the console
// goes back to reading, so a slow reply holds nothing up. Request lines are at
// most 511 characters (devctl's limit), a reply line at most 1023, and
// arguments are never logged. Off ESP32 (and on an ESP32 build without the
// console) supported() is false and addCommand() returns false.

declare const __gea_DeviceConsole: {
  supported(): boolean
  add(verb: string, handler: (request: number) => void): boolean
  verb(request: number): string
  args(request: number): string
  reply(request: number, line: string): boolean
}

function isLetter(code: number): boolean {
  return (code >= 65 && code <= 90) || (code >= 97 && code <= 122)
}

function isDigit(code: number): boolean {
  return code >= 48 && code <= 57
}

// 1-31 letters, digits, '-' or '_', starting with a letter.
function validVerb(verb: string): boolean {
  if (verb.length === 0 || verb.length > 31 || !isLetter(verb.charCodeAt(0))) return false
  for (let i = 0; i < verb.length; i++) {
    const code = verb.charCodeAt(i)
    if (!isLetter(code) && !isDigit(code) && code !== 45 && code !== 95) return false
  }
  return true
}

// An error code: lower-case letters, digits and '-' ("wrong-password").
function validCode(code: string): boolean {
  if (code.length === 0 || code.length > 63) return false
  for (let i = 0; i < code.length; i++) {
    const c = code.charCodeAt(i)
    if (!(c >= 97 && c <= 122) && !isDigit(c) && c !== 45) return false
  }
  return true
}

// Space-separated `key=value` tokens. A key is letters, digits, '_', '-' or
// '.'; a value is any printable text without spaces (base64url for bytes).
function validFields(fields: string): boolean {
  if (fields === '') return true
  const tokens = fields.split(' ')
  for (let t = 0; t < tokens.length; t++) {
    const token = tokens[t]
    const equals = token.indexOf('=')
    if (equals <= 0) return false
    for (let i = 0; i < token.length; i++) {
      const c = token.charCodeAt(i)
      if (c <= 32 || c === 127) return false
      if (i < equals && !isLetter(c) && !isDigit(c) && c !== 95 && c !== 45 && c !== 46) return false
    }
  }
  return true
}

/** One request a handler received. Answer it exactly once with ok() or error(). */
export class ConsoleRequest {
  /** The verb as the app registered it ("MYAPP-STATUS"). */
  readonly verb: string
  /** Everything after the verb, trimmed: the raw argument string. Never log it. */
  readonly args: string
  private request: number
  private answered: boolean

  constructor(request: number, verb: string, args: string) {
    this.request = request
    this.verb = verb
    this.args = args
    this.answered = false
  }

  /** Whether ok() or error() already answered this request. */
  get replied(): boolean {
    return this.answered
  }

  /**
   * The value of a `key=value` token in the arguments ("" when there is none):
   * `GEADEV MYAPP-WIFI id=4 ssid=...` gives param('id') === '4'.
   */
  param(key: string): string {
    if (this.args === '') return ''
    const tokens = this.args.split(' ')
    const prefix = key + '='
    for (let i = 0; i < tokens.length; i++) {
      if (tokens[i].indexOf(prefix) === 0) return tokens[i].substring(prefix.length)
    }
    return ''
  }

  /**
   * Prints `GEADEV:OK <VERB> <fields>`. `fields` is space-separated
   * `key=value` tokens, e.g. `'id=3 app=myapp'`; values may not contain
   * spaces. False when the request was already answered or the line could not
   * be written; a malformed `fields` throws.
   */
  ok(fields: string = ''): boolean {
    if (!validFields(fields)) throw new RangeError('Invalid console reply fields')
    return this.send('GEADEV:OK ' + this.verb + (fields === '' ? '' : ' ' + fields))
  }

  /**
   * Prints `GEADEV:ERR <VERB> <code> <fields>`, e.g. error('wrong-password',
   * 'id=4'). `code` is lower-case letters, digits and '-'.
   */
  error(code: string, fields: string = ''): boolean {
    if (!validCode(code)) throw new RangeError('Invalid console error code')
    if (!validFields(fields)) throw new RangeError('Invalid console reply fields')
    return this.send('GEADEV:ERR ' + this.verb + ' ' + code + (fields === '' ? '' : ' ' + fields))
  }

  private send(line: string): boolean {
    if (this.answered) return false
    if (line.length > 1023) throw new RangeError('Console reply longer than 1023 characters')
    this.answered = true
    return __gea_DeviceConsole.reply(this.request, line)
  }
}

export class DeviceConsole {
  /** Whether this build has a device console the app can add commands to (ESP32 with devctl). */
  static supported(): boolean {
    return typeof __gea_DeviceConsole !== 'undefined' && __gea_DeviceConsole.supported()
  }

  /**
   * Adds `verb` (1-31 letters, digits, '-' or '_', starting with a letter;
   * matched without regard to case) to the device console. The handler runs
   * on the app thread for each request. Adding a verb again replaces its
   * handler. False where there is no console, or when its command table (16
   * commands, shared with the rest of the firmware) is full. An invalid verb
   * throws. A handler that throws before answering replies
   * `GEADEV:ERR <VERB> internal-error`, and the error goes on to the app.
   */
  static addCommand(verb: string, handler: (request: ConsoleRequest) => void): boolean {
    if (!validVerb(verb)) throw new RangeError('Invalid console verb')
    if (!DeviceConsole.supported()) return false
    return __gea_DeviceConsole.add(verb, (request: number) => {
      const pending = new ConsoleRequest(request, __gea_DeviceConsole.verb(request), __gea_DeviceConsole.args(request))
      try {
        handler(pending)
      } catch (error) {
        // The computer is waiting for one line: a handler that throws before
        // answering still gets `GEADEV:ERR <VERB> internal-error`.
        if (!pending.replied) pending.error('internal-error')
        throw error
      }
    })
  }
}
