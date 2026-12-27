import { Component } from '@geastack/core'
import { list } from './ListStore'

export class PlainRows extends Component {
  template() {
    return (
      <div class="rows plain">
        {list.items.map((item) => (
          <div key={item.id} class="row">
            <span class="name">{item.name}</span>
            <span class="note">{item.note}</span>
          </div>
        ))}
      </div>
    )
  }
}
