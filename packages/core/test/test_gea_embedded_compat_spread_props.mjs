// `{...object}` in JSX, written out by name for a native build: see
// scripts/gea-embedded-compat-spread-props.mjs. The sources here are staged
// the way a build stages them and read through the staged project's options.
import assert from 'node:assert/strict'
import path from 'node:path'
import { createRequire } from 'node:module'
import { fileURLToPath } from 'node:url'

import { transformGeaEmbeddedCompatSource } from '../scripts/gea-embedded-compat-transform.mjs'
import { SpreadPropsError, writeOutSpreadProps } from '../scripts/gea-embedded-compat-spread-props.mjs'

const ts = createRequire(import.meta.url)('typescript')
const testDir = path.dirname(fileURLToPath(import.meta.url))
const runtime = path.resolve(testDir, '../runtime.ts')
// A directory that is not on the disk: every source comes from the overlay.
const appDir = path.join(testDir, 'fixtures', 'gea-spread-props-cases')
const compilerOptions = {
  target: ts.ScriptTarget.ES2022,
  module: ts.ModuleKind.ESNext,
  moduleResolution: ts.ModuleResolutionKind.Bundler,
  lib: ['lib.es2022.d.ts'],
  strict: true,
  noEmit: true,
  skipLibCheck: true,
  jsx: ts.JsxEmit.Preserve,
  types: [],
  baseUrl: appDir,
  paths: { '@geastack/core': [runtime], '@geajs/core': [runtime], 'gea-embedded': [runtime] },
}

const shared = {
  'Board.tsx': `
    import { Store } from '@geastack/core'
    export interface Task { id: number; label: string; note: string }
    export interface Profile { name: string; role: string }
    export class Board extends Store {
      title = 'Board'
      owner = 'Ada'
      profile: Profile = { name: 'Lin', role: 'Lead' }
      guest?: Profile
      tasks: Task[] = []
      private secret = 1
      get initials() { return this.owner.slice(0, 1) }
      rename() { this.title = 'Renamed' }
    }
    export const board = new Board()
  `,
  'Heading.tsx': `
    export function Heading({ title, owner }: { title?: string; owner?: string }) {
      return <div><span>{title}</span><span>{owner}</span></div>
    }
  `,
  'Person.tsx': `
    import { Component } from '@geastack/core'
    import type { GeaElement } from '@geastack/core'
    export class Person extends Component<GeaElement, { name?: string; role?: string }> {
      template({ name, role }: { name?: string; role?: string }) {
        return <div><span>{name}</span><span>{role}</span></div>
      }
    }
  `,
  'TaskRow.tsx': `
    export function TaskRow({ label, note }: { label: string; note: string }) {
      return <div><span>{label}</span><span>{note}</span></div>
    }
  `,
  'Shell.tsx': `
    import type { GeaJsxElement } from '@geastack/core'
    export function Shell({ title, footer, children }: { title?: string; footer?: GeaJsxElement; children?: unknown }) {
      return <div><span>{title}</span>{footer}{children}</div>
    }
  `,
  'Summary.tsx': `
    export function Summary({ title, owner, initials, rename }: { title?: string; owner?: string; initials?: string; rename?: () => void }) {
      return <div onClick={rename}>{title}{owner}{initials}</div>
    }
  `,
}
const imports = `
  import { Component } from '@geastack/core'
  import { board } from './Board'
  import type { Profile } from './Board'
  import { Heading } from './Heading'
  import { Person } from './Person'
  import { TaskRow } from './TaskRow'
  import { Shell } from './Shell'
  import { Summary } from './Summary'
`

// Stages the sources, writes the spreads out, and gives the new text by file name.
function writeOut(cases) {
  const overlay = new Map()
  for (const [name, source] of Object.entries({ ...shared, ...cases })) {
    const file = path.join(appDir, name)
    overlay.set(file, transformGeaEmbeddedCompatSource(source, file))
  }
  const written = writeOutSpreadProps({
    ts,
    files: [...overlay.keys()],
    overlay,
    compilerOptions,
    nameOf: (file) => path.relative(appDir, file),
  })
  const out = {}
  for (const [file, text] of written) out[path.relative(appDir, file)] = text
  return { out, overlay }
}

// The opening tags of a component or an element in a text, on one line each.
function tags(text, tag) {
  const found = []
  const pattern = new RegExp(`<${tag}(?=[\\s/>])`, 'g')
  for (let match; (match = pattern.exec(text)); ) {
    let depth = 0
    let end = match.index
    for (; end < text.length; end++) {
      const char = text[end]
      if (char === '{') depth++
      else if (char === '}') depth--
      else if (char === '>' && depth === 0) break
    }
    found.push(text.slice(match.index, end + 1).replace(/\s+/g, ' ').replace(/ ?\/>$/, ' />'))
  }
  return found
}

const view = (body, before = '') => `${imports}${before}
  export class View extends Component {
    template() {
      return (${body})
    }
  }
`

// ─── What is written ─────────────────────────────────────────────────────────

const { out, overlay } = writeOut({
  'Literal.tsx': view(`<Heading {...{ title: board.title, owner: 'Ada' }} />`),
  'Shorthand.tsx': view(`<Heading {...{ title, 'owner': 'Ada' }} />`, `const title = 'T'`),
  'Quoted.tsx': view(`<Heading {...{ ['title']: 'T' }} />`),
  'Before.tsx': view(`<Heading title="Before" {...{ owner: 'Literal' }} />`),
  'After.tsx': view(`<Heading {...{ title: 'Lost', owner: 'Kept' }} title="Won" />`),
  'Over.tsx': view(`<Heading title="Lost" {...{ title: 'Won' }} />`),
  'Typed.tsx': view(`<Person {...board.profile} />`),
  'TypedOver.tsx': view(`<Person name="Lost" {...board.profile} role="Won" />`),
  'Row.tsx': view(`<div>{board.tasks.map((task) => <TaskRow key={task.id} {...task} />)}</div>`),
  'Key.tsx': view(`<TaskRow {...{ key: 9, label: 'L', note: 'N' }} />`),
  'Handed.tsx': `${imports}
    export function Card(props: { title?: string; owner?: string; extra?: number }) {
      return <div><Heading {...props} /></div>
    }
  `,
  'HandedClass.tsx': `${imports}
    export class Card extends Component {
      declare props: { title?: string; owner?: string }
      template() {
        return <div><Heading {...this.props} /></div>
      }
    }
  `,
  'Element.tsx': view(`<div {...frame}><span {...{ class: 'tag', 'data-kind': 'note' }}>Framed</span></div>`, `const frame = { class: 'frame' }`),
  'ElementKeys.tsx': view(`<div {...{ class: 'known', unheardOf: 1 }} />`),
  'Between.tsx': view(`<Shell {...{ title: 'T', children: 'no' }}><p>between</p></Shell>`),
  'Children.tsx': view(`<Shell {...{ title: 'T', children: 'yes' }} />`),
  'Instance.tsx': view(`<Summary {...board} />`),
  'Missing.tsx': view(`<Person {...board.guest} />`),
  'Condition.tsx': view(`<Person {...(board.guest ?? board.profile)} />`),
  'Inner.tsx': view(`<Person {...{ ...board.profile, role: 'Boss' }} />`),
  'Nested.tsx': view(`<Shell {...{ title: 'Outer' }} footer={<Heading {...{ title: 'Inner' }} />} />`),
  'NestedInLiteral.tsx': view(`<Shell {...{ title: 'Outer', footer: <Heading {...{ owner: 'Inner' }} /> }} />`),
  'Cast.tsx': view(`<Person {...(board.profile as Profile)} />`),
  'Lines.tsx': view(`<Heading
        title="Before"
        {...{
          owner: 'Literal',
        }}
      />`),
  'Untyped.tsx': `${imports}
    import { Loose } from './nowhere'
    export class View extends Component {
      template() {
        return <Loose {...board.profile} />
      }
    }
  `,
  'NoSpread.tsx': view(`<Heading title={board.title} />`),
  'ObjectSpread.tsx': view(`<Heading title={({ ...board.profile }).name} />`),
})

assert.deepEqual(tags(out['Literal.tsx'], 'Heading'), [`<Heading title={board.title} owner={'Ada'} />`])
assert.deepEqual(tags(out['Shorthand.tsx'], 'Heading'), [`<Heading title={title} owner={'Ada'} />`])
assert.deepEqual(tags(out['Quoted.tsx'], 'Heading'), [`<Heading title={'T'} />`])
// What stands before a spread keeps its place, and gives way to a key of the object.
assert.deepEqual(tags(out['Before.tsx'], 'Heading'), [`<Heading title="Before" owner={'Literal'} />`])
assert.deepEqual(tags(out['After.tsx'], 'Heading'), [`<Heading title="Won" owner={'Kept'} />`])
assert.deepEqual(tags(out['Over.tsx'], 'Heading'), [`<Heading title={'Won'} />`])
// An object that is not a literal gives the keys of its type.
assert.deepEqual(tags(out['Typed.tsx'], 'Person'), [`<Person name={board.profile.name} role={board.profile.role} />`])
assert.deepEqual(tags(out['TypedOver.tsx'], 'Person'), [`<Person name={board.profile.name} role="Won" />`])
// A key that the component does not take is left out, and so is the key of a row.
assert.deepEqual(tags(out['Row.tsx'], 'TaskRow'), [`<TaskRow key={task.id} label={task.label} note={task.note} />`])
assert.deepEqual(tags(out['Key.tsx'], 'TaskRow'), [`<TaskRow label={'L'} note={'N'} />`])
// A component hands its own props on.
assert.deepEqual(tags(out['Handed.tsx'], 'Heading'), [`<Heading title={props.title} owner={props.owner} />`])
assert.deepEqual(tags(out['HandedClass.tsx'], 'Heading'), [`<Heading title={this.props.title} owner={this.props.owner} />`])
// A plain element takes its attributes the same way.
assert.deepEqual(tags(out['Element.tsx'], 'div'), [`<div class={frame.class}>`])
assert.deepEqual(tags(out['Element.tsx'], 'span'), [`<span class={'tag'} data-kind={'note'}>`])
// The framework's own types say which attributes an element takes.
assert.deepEqual(tags(out['ElementKeys.tsx'], 'div'), [`<div class={'known'} />`])
// What stands between the tags is the children, whatever an object has.
assert.deepEqual(tags(out['Between.tsx'], 'Shell'), [`<Shell title={'T'}>`])
assert.deepEqual(tags(out['Children.tsx'], 'Shell'), [`<Shell title={'T'} children={'yes'} />`])
// An object of a class gives its fields: not its methods, its getters or what is private.
assert.deepEqual(tags(out['Instance.tsx'], 'Summary'), [`<Summary title={board.title} owner={board.owner} />`])
// An object that may be missing is read with \`?.\`.
assert.deepEqual(tags(out['Missing.tsx'], 'Person'), [`<Person name={board.guest?.name} role={board.guest?.role} />`])
assert.deepEqual(tags(out['Condition.tsx'], 'Person'), [
  `<Person name={(board.guest ?? board.profile)?.name} role={(board.guest ?? board.profile)?.role} />`,
])
assert.deepEqual(tags(out['Inner.tsx'], 'Person'), [`<Person name={board.profile.name} role={'Boss'} />`])
assert.deepEqual(tags(out['Cast.tsx'], 'Person'), [`<Person name={board.profile.name} role={board.profile.role} />`])
// A spread inside the value of another attribute, and inside the object of another spread.
assert.deepEqual(tags(out['Nested.tsx'], 'Shell'), [`<Shell title={'Outer'} footer={<Heading title={'Inner'} />} />`])
assert.deepEqual(tags(out['NestedInLiteral.tsx'], 'Shell'), [`<Shell title={'Outer'} footer={<Heading owner={'Inner'} />} />`])
// The lines after a tag keep their numbers.
assert.equal(out['Lines.tsx'].split('\n').length, overlay.get(path.join(appDir, 'Lines.tsx')).split('\n').length)
assert.deepEqual(tags(out['Lines.tsx'], 'Heading'), [`<Heading title="Before" owner={'Literal'} />`])
// A tag whose props are not known takes every key.
assert.deepEqual(tags(out['Untyped.tsx'], 'Loose'), [`<Loose name={board.profile.name} role={board.profile.role} />`])
// A file without a spread attribute is left alone.
assert.equal('NoSpread.tsx' in out, false)
assert.equal('ObjectSpread.tsx' in out, false)
assert.equal('Board.tsx' in out, false)
for (const text of Object.values(out)) assert.equal(/\{\s*\.\.\./.test(text.replace(/\(\{ \.\.\.board\.profile \}\)/, '')), false)

// ─── What stops the build ────────────────────────────────────────────────────

function refuses(name, body, pattern, before = '') {
  assert.throws(
    () => writeOut({ [name]: view(body, before) }),
    (error) => {
      assert.ok(error instanceof SpreadPropsError, String(error))
      assert.match(error.message, new RegExp(`^${name.replace('.', '\\.')}:\\d+:\\d+: `))
      assert.match(error.message, pattern)
      return true
    },
    name,
  )
}

// An optional key after a name that is already given: which one wins is not known.
refuses('Optional.tsx', `<Heading title="Before" {...props} />`, /"title" stands before \{\.\.\.props\}/, `const props: { title?: string } = {}`)
refuses('MissingAfter.tsx', `<Person name="Before" {...board.guest} />`, /"name" stands before \{\.\.\.board\.guest\}/)
refuses(
  'Two.tsx',
  `<Heading {...{ title: 'A' }} {...props} />`,
  /\{\.\.\.\{ title: 'A' \}\} and \{\.\.\.props\} can both give "title"/,
  `const props: { title?: string } = {}`,
)
// An object whose type does not say which keys it has.
refuses('Any.tsx', `<Heading {...props} />`, /the keys of \{\.\.\.props\} are not known when the app is built: its type is any/, `const props: any = {}`)
refuses('Record.tsx', `<Heading {...props} />`, /can have any key/, `const props: Record<string, string> = {}`)
refuses(
  'Union.tsx',
  `<Heading {...props} />`,
  /one of 2 types that have different keys/,
  `declare const props: { title: string } | { owner: string }`,
)
refuses('Text.tsx', `<Heading {...props} />`, /is not an object with named keys/, `const props: string = 'abc'`)
// An object that would be worked out once for each key.
refuses('Call.tsx', `<Heading {...make()} />`, /would be worked out once for each/, `const make = () => ({ title: 'T' })`)
// A key that has no name when the app is built.
refuses('Computed.tsx', `<Heading {...{ [name]: 'T' }} />`, /has a key that cannot be written out/, `const name = String(1)`)
refuses('Getter.tsx', `<Heading {...{ get title() { return 'T' } }} />`, /has a key that cannot be written out/)

console.log('gea embedded compat spread props: ok')
