import { Component, Store, mount } from '@geastack/core'
import { caption } from './caption'
import './panel.css'

class PanelState extends Store {
  label = caption
}

const panel = new PanelState()

class App extends Component {
  template() {
    return <div class="status-panel">{panel.label}</div>
  }
}

mount(App)
