import { Component } from '@geastack/core'
import { BadgeRows } from './BadgeRows'
import { LabelRows } from './LabelRows'
import { list } from './ListStore'
import { PlainRows } from './PlainRows'
import { TagRows } from './TagRows'
import { Two } from './Two'
import { TwoRows } from './TwoRows'
import { WholeRows } from './WholeRows'

// The root draws one list itself. Every other list has a component of its
// own, so that nothing else its owner reads can bring it up to date.
export class App extends Component {
  template() {
    return (
      <div class="app">
        <button class="again" onClick={() => list.renameAgain()}>
          Again
        </button>
        <div class="rows root">
          {list.items.map((item) => (
            <Two key={item.id} name={item.name} note={item.note} />
          ))}
        </div>
        <PlainRows />
        <LabelRows />
        <TwoRows />
        <TagRows />
        <BadgeRows />
        <WholeRows />
      </div>
    )
  }
}
