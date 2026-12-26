import { Store } from '@geastack/core'

export interface Task {
  id: number
  label: string
  note: string
}

export interface Profile {
  name: string
  role: string
}

export class BoardStore extends Store {
  title = 'Board'
  owner = 'Ada'
  profile: Profile = { name: 'Lin', role: 'Lead' }
  tasks: Task[] = [
    { id: 1, label: 'Alpha', note: 'first' },
    { id: 2, label: 'Beta', note: 'second' },
  ]

  rename() {
    this.title = 'Renamed'
    this.owner = 'Grace'
    this.profile.role = 'Chief'
    this.tasks[0].label = 'Gamma'
  }
}

export const board = new BoardStore()
