import { Component } from '@geastack/core'
import { list } from './ListStore'
import { Two } from './Two'

export class TwoRows extends Component {
  template() {
    return (
      <div class="rows two">
        {list.items.map((item) => (
          <Two key={item.id} name={item.name} note={item.note} />
        ))}
      </div>
    )
  }
}
