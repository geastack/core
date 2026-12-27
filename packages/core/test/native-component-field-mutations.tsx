import { Component, Store } from '@geastack/core'

// Every way a component (or store) field can change after construction, each
// driven by a button and each shown by a text node, so the driver can click and
// read what the screen says. A component field a template reads is a cell only
// when the program can change it later; a change the compiler fails to see
// leaves its text showing the old value.

class Channel extends Store {
  active = 1
  left = { level: 0 }
  right = { level: 0 }
  get current(): { level: number } {
    return this.active === 1 ? this.left : this.right
  }
  // A write through a getter's result: ticks the revision of every field the
  // getter can answer.
  bump(): void {
    this.current.level = this.current.level + 1
  }
}

const channel = new Channel()

class Panel extends Component {
  open = false
  rows: string[] = []
  config = { level: 0 }
  count = 0
  copied: { on: boolean }[] = [{ on: false }]
  iterated: { on: boolean }[] = [{ on: false }]
  title = 'panel'

  // A plain field write.
  toggle(): void {
    this.open = !this.open
  }
  // A push into an array the field holds; the field itself is never reassigned.
  push(): void {
    this.rows.push('row')
  }
  // A write into an object the field holds.
  nest(): void {
    this.config.level = this.config.level + 1
  }
  // A write through an alias of `this`.
  alias(): void {
    const self = this
    self.count = self.count + 1
  }
  // A write into an element reached through a copy of the array.
  copy(): void {
    const first = this.copied.slice()[0]
    if (first !== undefined) first.on = true
  }
  // A write into an element reached through an iterator.
  iterate(): void {
    for (const row of this.iterated.values()) row.on = true
  }

  template(): JSX.Element {
    return (
      <div id="fm-panel">
        <span id="fm-title">{this.title}</span>
        <span id="fm-open">{this.open ? 'open' : 'closed'}</span>
        <span id="fm-rows">{`${this.rows.length}`}</span>
        <span id="fm-config">{`${this.config.level}`}</span>
        <span id="fm-count">{`${this.count}`}</span>
        <span id="fm-copied">{this.copied[0]?.on ? 'on' : 'off'}</span>
        <span id="fm-iterated">{this.iterated[0]?.on ? 'on' : 'off'}</span>
        <button id="fm-toggle" onClick={() => this.toggle()} />
        <button id="fm-push" onClick={() => this.push()} />
        <button id="fm-nest" onClick={() => this.nest()} />
        <button id="fm-alias" onClick={() => this.alias()} />
        <button id="fm-copy" onClick={() => this.copy()} />
        <button id="fm-iterate" onClick={() => this.iterate()} />
      </div>
    )
  }
}

// A child whose rendered value is computed from a prop in a local, as a knob
// computes its rotation: a prop change must update it in place, not rebuild it.
function Gauge(props: { value: number }) {
  const shown = `level ${props.value * 2}`
  return <span id="fm-gauge">{shown}</span>
}

const root = (
  <div id="fm-root">
    <Panel />
    <Gauge value={channel.current.level} />
    <span id="fm-channel">{`${channel.current.level}`}</span>
    <button id="fm-bump" onClick={() => channel.bump()} />
  </div>
)
void root
