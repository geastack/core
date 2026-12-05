import { Store } from '@geastack/core'

// A live transcript: turns are appended, words are written into one turn's
// text, and old turns scroll off the front. Each row's text is bound to its
// turn, and the list follows the array's own push/splice changes, so none of
// these may rebuild a row that is still listed. Reassigning the array is a
// reset, and rebuilds.
interface Turn {
  name: string
  text: string
}

class Live extends Store {
  turns: Turn[] = [
    { name: 'A', text: '' },
    { name: 'B', text: '' }
  ]
  added = 0

  write(word: string): void {
    const turn = this.turns[0]
    if (turn) turn.text = turn.text + word
  }

  add(): void {
    this.added = this.added + 1
    this.turns.push({ name: `C${this.added}`, text: '' })
  }

  insert(): void {
    this.turns.splice(1, 0, { name: 'M', text: '' })
  }

  drop(): void {
    this.turns.splice(0, 1)
  }

  replace(): void {
    this.turns = this.turns.slice(1)
  }
}

const live = new Live()

const root = (
  <div id="list-root">
    <div id="list-rows">
      {live.turns.map((turn) => (
        <div class="list-row">
          <span class="list-name">{turn.name}</span>
          <span class="list-text">{turn.text}</span>
        </div>
      ))}
    </div>
    <button id="list-write" onClick={() => live.write('x')} />
    <button id="list-add" onClick={() => live.add()} />
    <button id="list-insert" onClick={() => live.insert()} />
    <button id="list-drop" onClick={() => live.drop()} />
    <button id="list-replace" onClick={() => live.replace()} />
  </div>
)
void root
