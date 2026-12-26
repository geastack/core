import { Component } from '@geastack/core'
import { board } from './BoardStore'
import { Heading } from './Heading'
import { Person } from './Person'
import { TaskRow } from './TaskRow'

const frame = { class: 'frame' }

export class Named extends Component {
  template() {
    return (
      <div class="half">
        <Heading title={board.title} owner={board.owner} />
        <div class="card">
          <Heading title="Forwarded" owner={board.owner} />
        </div>
        <Heading title="Before" owner="Literal" />
        <Heading title="Won" owner="Kept" />
        <Person name={board.profile.name} role={board.profile.role} />
        <div class={frame.class}>
          <span class="tag">Framed</span>
        </div>
        <div class="tasks">
          {board.tasks.map((task) => (
            <TaskRow key={task.id} label={task.label} note={task.note} />
          ))}
        </div>
      </div>
    )
  }
}
