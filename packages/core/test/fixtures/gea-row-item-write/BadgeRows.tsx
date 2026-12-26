import { Component } from '@geastack/core'
import { Badge } from './Badge'
import { list } from './ListStore'

export class BadgeRows extends Component {
  template() {
    return (
      <div class="rows badge">
        {list.items.map((item) => (
          <Badge key={item.id} name={item.name} note={item.note} />
        ))}
      </div>
    )
  }
}
