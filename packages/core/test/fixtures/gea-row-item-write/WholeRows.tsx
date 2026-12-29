import { Component } from '@geastack/core'
import { list } from './ListStore'
import { Whole } from './Whole'

export class WholeRows extends Component {
  template() {
    return (
      <div class="rows whole">
        {list.items.map((item) => (
          <Whole key={item.id} item={item} />
        ))}
      </div>
    )
  }
}
