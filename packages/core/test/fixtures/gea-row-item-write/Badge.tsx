import { Component } from '@geastack/core'
import type { GeaElement } from '@geastack/core'

// A class component given two fields of the item.
export class Badge extends Component<GeaElement, { name: string; note: string }> {
  template({ name, note }: { name: string; note: string }) {
    return (
      <div class="row">
        <span class="name">{name}</span>
        <span class="note">{note}</span>
      </div>
    )
  }
}
