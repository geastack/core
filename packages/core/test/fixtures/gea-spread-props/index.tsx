import { mount } from '@geastack/core'
import { App } from './App'
import { board } from './BoardStore'

mount(App)
board.rename()
