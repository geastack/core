import type { Item } from './ListStore'

// The whole item, read field by field here.
export function Whole({ item }: { item: Item }) {
  return (
    <div class="row">
      <span class="name">{item.name}</span>
      <span class="note">{item.note}</span>
    </div>
  )
}
