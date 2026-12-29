import { Component } from '@geastack/core'
import type { GeaElement } from '@geastack/core'

export class Person extends Component<GeaElement, { name: string; role: string }> {
  template({ name, role }: { name: string; role: string }) {
    return (
      <div class="person">
        <span class="name">{name}</span>
        <span class="role">{role}</span>
      </div>
    )
  }
}
