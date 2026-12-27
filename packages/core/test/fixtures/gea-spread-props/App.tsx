import { Component } from '@geastack/core'
import { Named } from './Named'
import { Spread } from './Spread'

// The same screen twice: once with spread attributes, once with every
// attribute written by name. The test holds the two halves against each other.
export class App extends Component {
  template() {
    return (
      <div class="app">
        <Spread />
        <Named />
      </div>
    )
  }
}
