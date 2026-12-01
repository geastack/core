// Native menus: `Menu` and `MenuItem` over the flat `__gea_Menu` handle API
// (host/menu.h, host/menu.cpp; host/menu_apple.mm on macOS). Today a menu is
// the right-click menu of the macOS menu bar item (`MenuBar.setMenu`).
//
// Each item creates its native item in its constructor; a click is queued by
// the platform and the item's current `onClick` runs on the app thread at the
// start of the next frame. Every setter caches its value and crosses to
// native only when it changes, so an app can sync its menu every frame.
// Off macOS the native calls store nothing and never fire.

declare const __gea_Menu: {
  create(): number
  item(label: string, key: string, modifiers: number, role: string, onClick: () => void): number
  separator(): number
  append(menu: number, item: number): void
  clear(menu: number): void
  setLabel(item: number, label: string): void
  setEnabled(item: number, enabled: boolean): void
  setChecked(item: number, checked: boolean): void
  setVisible(item: number, visible: boolean): void
  setSymbol(item: number, symbol: string): void
  setSubmenu(item: number, menu: number): void
  release(handle: number): void
}

// gea::host::MenuFacade's modifier bits.
const kCommand = 1
const kShift = 2
const kAlt = 4
const kControl = 8

export interface MenuItemOptions {
  label?: string
  /** Runs on the app thread at the start of the next frame. */
  onClick?: () => void
  /** Defaults to true. */
  enabled?: boolean
  /** Shows a checkmark; the app owns the state. */
  checked?: boolean
  /** Defaults to true. */
  visible?: boolean
  /** 'Cmd+Q', 'Cmd+Shift+R', 'Alt+Enter'. */
  shortcut?: string
  /** An SF Symbol name shown beside the label. */
  symbol?: string
  submenu?: Menu
  /** 'quit' terminates the app natively; the label defaults to "Quit <App>". */
  role?: 'quit'
}

// 'Cmd+Shift+R' -> key 'r', modifiers kCommand | kShift. The key is one
// lower-case character or a lower-case key name ('enter', 'f5', 'up');
// host/menu.h lists the names.
let parsedKey = ''
let parsedModifiers = 0

function parseShortcut(shortcut: string): void {
  parsedKey = ''
  parsedModifiers = 0
  if (shortcut === '') return
  const parts = shortcut.split('+')
  for (let i = 0; i < parts.length; i++) {
    const raw = parts[i].trim()
    // 'Cmd++' splits into ['Cmd', '', '']: the key is '+'.
    if (raw === '') {
      if (i === parts.length - 1) parsedKey = '+'
      continue
    }
    const part = raw.toLowerCase()
    const bit = i < parts.length - 1 ? modifierBit(part) : 0
    if (bit !== 0) parsedModifiers |= bit
    else parsedKey = part === 'esc' ? 'escape' : part === 'pgup' ? 'pageup' : part === 'pgdn' ? 'pagedown' : part
  }
}

function modifierBit(part: string): number {
  if (part === 'cmd' || part === 'command' || part === 'meta' || part === 'super' || part === 'cmdorctrl') return kCommand
  if (part === 'shift') return kShift
  if (part === 'alt' || part === 'option' || part === 'opt') return kAlt
  if (part === 'ctrl' || part === 'control') return kControl
  return 0
}

function noClick(): void {}

// MenuItem.separator() builds through the constructor; this tells it to ask
// native for a separator instead of a titled item.
let buildingSeparator = false

export class MenuItem {
  private handle: number
  private labelValue: string
  private enabledValue: boolean
  private checkedValue: boolean
  private visibleValue: boolean
  private symbolValue: string
  private submenuValue: Menu | null
  private clickValue: (() => void) | null

  constructor(options: MenuItemOptions) {
    this.labelValue = options.label ?? ''
    this.enabledValue = options.enabled ?? true
    this.checkedValue = options.checked ?? false
    this.visibleValue = options.visible ?? true
    this.symbolValue = ''
    this.submenuValue = null
    this.clickValue = options.onClick ?? null
    if (buildingSeparator) {
      this.handle = __gea_Menu.separator()
      return
    }
    parseShortcut(options.shortcut ?? '')
    const role = options.role ?? ''
    this.handle = __gea_Menu.item(this.labelValue, parsedKey, parsedModifiers, role, () => this.fire())
    if (!this.enabledValue) __gea_Menu.setEnabled(this.handle, false)
    if (this.checkedValue) __gea_Menu.setChecked(this.handle, true)
    if (!this.visibleValue) __gea_Menu.setVisible(this.handle, false)
    const symbol = options.symbol ?? ''
    if (symbol !== '') this.symbol = symbol
    const submenu = options.submenu
    if (submenu !== undefined) this.submenu = submenu
  }

  static separator(): MenuItem {
    buildingSeparator = true
    const item = new MenuItem({})
    buildingSeparator = false
    return item
  }

  get label(): string {
    return this.labelValue
  }

  set label(value: string) {
    if (value === this.labelValue) return
    this.labelValue = value
    if (this.handle >= 0) __gea_Menu.setLabel(this.handle, value)
  }

  get enabled(): boolean {
    return this.enabledValue
  }

  set enabled(value: boolean) {
    if (value === this.enabledValue) return
    this.enabledValue = value
    if (this.handle >= 0) __gea_Menu.setEnabled(this.handle, value)
  }

  get checked(): boolean {
    return this.checkedValue
  }

  set checked(value: boolean) {
    if (value === this.checkedValue) return
    this.checkedValue = value
    if (this.handle >= 0) __gea_Menu.setChecked(this.handle, value)
  }

  get visible(): boolean {
    return this.visibleValue
  }

  set visible(value: boolean) {
    if (value === this.visibleValue) return
    this.visibleValue = value
    if (this.handle >= 0) __gea_Menu.setVisible(this.handle, value)
  }

  /** The SF Symbol shown beside the label; '' for none. */
  get symbol(): string {
    return this.symbolValue
  }

  set symbol(value: string) {
    if (value === this.symbolValue) return
    this.symbolValue = value
    if (this.handle >= 0) __gea_Menu.setSymbol(this.handle, value)
  }

  get submenu(): Menu | null {
    return this.submenuValue
  }

  set submenu(value: Menu | null) {
    if (value === this.submenuValue) return
    this.submenuValue = value
    if (this.handle >= 0) __gea_Menu.setSubmenu(this.handle, value === null ? -1 : value.nativeHandle())
  }

  /** Reassignable: a click runs whichever function is set when it arrives. */
  get onClick(): (() => void) | null {
    return this.clickValue
  }

  set onClick(value: (() => void) | null) {
    this.clickValue = value
  }

  /** Runs the current onClick, as a click does. */
  fire(): void {
    const click = this.clickValue ?? noClick
    click()
  }

  /** @internal The native item, -1 once released. */
  nativeHandle(): number {
    return this.handle
  }

  /** @internal Called by Menu.destroy(). */
  releaseNative(): void {
    if (this.handle < 0) return
    const submenu = this.submenuValue
    if (submenu !== null) submenu.destroy()
    __gea_Menu.release(this.handle)
    this.handle = -1
  }
}

export class Menu {
  private handle: number
  private list: MenuItem[]

  constructor(items: MenuItem[] = []) {
    this.handle = __gea_Menu.create()
    this.list = []
    for (const item of items) this.append(item)
  }

  get items(): readonly MenuItem[] {
    return this.list
  }

  /** An item lives in one menu: appending it to another moves it natively. */
  append(item: MenuItem): void {
    this.list.push(item)
    if (this.handle >= 0) __gea_Menu.append(this.handle, item.nativeHandle())
  }

  /** Removes every item; the items stay usable and can be appended again. */
  clear(): void {
    this.list = []
    if (this.handle >= 0) __gea_Menu.clear(this.handle)
  }

  /** Releases the native menu, its items (and their submenus) and their callbacks. */
  destroy(): void {
    if (this.handle < 0) return
    const items = this.list
    this.list = []
    for (const item of items) item.releaseNative()
    __gea_Menu.release(this.handle)
    this.handle = -1
  }

  /** @internal The native menu, -1 once destroyed. */
  nativeHandle(): number {
    return this.handle
  }
}
