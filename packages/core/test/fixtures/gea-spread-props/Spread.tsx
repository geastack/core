import { Component } from '@geastack/core'
import { board } from './BoardStore'
import { Card } from './Card'
import { Heading } from './Heading'
import { Person } from './Person'
import { TaskRow } from './TaskRow'

const frame = { class: 'frame' }

export class Spread extends Component {
  template() {
    return (
      <div class="half">
        <Heading {...{ title: board.title, owner: board.owner }} />
        <Card title="Forwarded" owner={board.owner} />
        <Heading title="Before" {...{ owner: 'Literal' }} />
        <Heading {...{ title: 'Lost', owner: 'Kept' }} title="Won" />
        <Person {...board.profile} />
        <div {...frame}>
          <span {...{ class: 'tag' }}>Framed</span>
        </div>
        <div class="tasks">
          {board.tasks.map((task) => (
            <TaskRow key={task.id} {...task} />
          ))}
        </div>
      </div>
    )
  }
}
