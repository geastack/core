import { Store } from '@geastack/core'

// A component whose `label` prop follows a store field through a call, the
// way a play button's label follows audio playback. A change must rewrite the
// span's text in place: the button keeps its node and its click listener, so a
// press that spans an update still lands.
class Player extends Store {
  position = 0
  picks = 0

  advance(): void {
    this.position = this.position + 1
  }

  pick(): void {
    this.picks = this.picks + 1
  }
}

const player = new Player()

function playLabel(position: number): string {
  return `PAUSE ${position}`
}

function BracketButton(props: { label: string; onPick: () => void }) {
  return (
    <div id="prop-button" onClick={() => props.onPick()}>
      <span id="prop-label">{props.label}</span>
    </div>
  )
}

const root = (
  <div id="prop-root">
    <BracketButton label={playLabel(player.position)} onPick={() => player.pick()} />
    <button id="prop-advance" onClick={() => player.advance()} />
    <span id="prop-picks">{player.picks}</span>
  </div>
)
void root
