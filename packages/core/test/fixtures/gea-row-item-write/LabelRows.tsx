import { Component } from '@geastack/core'
import { Label } from './Label'
import { list } from './ListStore'

export class LabelRows extends Component {
  template() {
    return (
      <div class="rows label">
        {list.items.map((item) => (
          <Label key={item.id} name={item.name} />
        ))}
      </div>
    )
  }
}
