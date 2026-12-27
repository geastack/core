import { Store } from '@geastack/core'

export interface Item {
  id: number
  name: string
  note: string
}

export class ListStore extends Store {
  items: Item[] = [
    { id: 1, name: 'Alpha', note: 'first' },
    { id: 2, name: 'Beta', note: 'second' },
  ]

  // Runs before the first frame is drawn.
  rename() {
    this.items[0].name = 'Gamma'
  }

  // Runs from a press, after frames were drawn.
  renameAgain() {
    this.items[0].name = 'Delta'
    this.items[1].note = 'third'
  }
}

export const list = new ListStore()
