import { Component } from '@geastack/core'
import { list } from './ListStore'
import { Tag } from './Tag'

export class TagRows extends Component {
  template() {
    return (
      <div class="rows tag">
        {list.items.map((item) => (
          <Tag key={item.id} name={item.name} />
        ))}
      </div>
    )
  }
}
