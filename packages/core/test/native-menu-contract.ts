// The Menu and MenuItem classes (runtime/menu.ts) and MenuBar.setMenu over
// their flat native handle API, run against test_native_menu_contract.cpp's
// recording fake platform.
import { Menu, MenuBar, MenuItem } from '@geastack/core'

let recording = false
let opens = 0
let record: MenuItem | null = null
let quality: MenuItem | null = null

// What a frame that mirrors app state does: it calls every setter, every
// time; only the values that changed cross to native.
function sync(): void {
  if (record === null || quality === null) return
  record.label = recording ? 'Stop Recording' : 'Start Recording'
  record.enabled = true
  record.checked = recording
  quality.visible = !recording
}

record = new MenuItem({
  label: 'Start Recording',
  shortcut: 'Cmd+Shift+R',
  onClick: () => {
    recording = !recording
    console.log('record clicked ' + String(recording))
    sync()
  },
})
const submenu = new Menu([new MenuItem({ label: 'Low', checked: true }), new MenuItem({ label: 'High', enabled: false })])
quality = new MenuItem({ label: 'Quality', symbol: 'dial.medium', submenu })
const menu = new Menu([
  new MenuItem({
    label: 'Open',
    shortcut: 'Alt+Enter',
    onClick: () => {
      opens++
      console.log('open clicked ' + String(opens))
      sync()
      if (record === null) return
      if (opens === 1) {
        record.onClick = () => console.log('second handler')
      } else {
        record.onClick = null
        record.fire()
        console.log('fired without handler')
      }
    },
  }),
  MenuItem.separator(),
  record,
  quality,
  new MenuItem({ role: 'quit', label: 'Quit Casey', shortcut: 'Cmd+Q' }),
])
MenuBar.setMenu(menu)
console.log('items ' + String(menu.items.length) + ' ' + menu.items[2].label + ' ' + String(menu.items[3].submenu !== null))

const doomed = new Menu()
doomed.append(
  new MenuItem({
    label: 'Self destruct',
    onClick: () => {
      console.log('destroying ' + String(doomed.items.length))
      doomed.destroy()
      console.log('destroyed ' + String(doomed.items.length))
      MenuBar.setMenu(null)
    },
  }),
)
