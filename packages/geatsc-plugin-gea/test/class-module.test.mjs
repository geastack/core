import assert from 'node:assert/strict'
import test from 'node:test'
import { projectClassModule } from '../dist/class-module.js'

function fixture() {
  return {
    stores: [],
    components: [
      {
        runtimeBase: 'reactive',
        exportName: 'Light',
        reactiveState: {
          fields: [{ name: 'lit', initializer: 'false', shape: { kind: 'literal', valueType: 'boolean' } }],
          methods: [{ name: 'turnOn', params: [], body: '{ this.lit = true; }' }]
        },
        template: {
          html: '<div><span>Light</span><span>false</span></div>',
          slots: [
            {
              index: 0,
              kind: 'event',
              walk: [0],
              walkKinds: [{ elem: 0 }],
              expr: '() => this.turnOn()',
              payload: { attrName: 'onClick' }
            },
            { index: 1, kind: 'text', walk: [1, 0], walkKinds: [{ elem: 1 }, { child: 0 }], expr: 'this.lit' }
          ]
        }
      }
    ]
  }
}

test('Gea slots resolve by element and text walks even when the initial content looks static', () => {
  const { tree, source } = projectClassModule(fixture())
  assert.equal(tree.children[0].text, 'Light')
  assert.equal(tree.children[0].click, 'turnOn')
  assert.equal(tree.children[1].text, undefined)
  assert.equal(tree.children[1].label, '__geaText1')
  assert.match(source, /lit: boolean = false;/)
  assert.match(source, /__geaText1\(\) { return \(this\.lit\); }/)
})

test('Unrepresentable Gea bindings fail before compilation', () => {
  const ir = fixture()
  const [handler, text] = ir.components[0].template.slots
  text.walkKinds[0].elem = 9
  assert.throws(() => projectClassModule(ir), /invalid walk/)
  text.walkKinds[0].elem = 1
  handler.expr = '() => this.turnOn(42)'
  assert.throws(() => projectClassModule(ir), /event/)
  ir.stores.push({})
  assert.throws(() => projectClassModule(ir), /self-contained/)
})

test('Array and record annotations come from Gea field shapes', () => {
  const ir = fixture()
  const fields = ir.components[0].reactiveState.fields
  fields.push({
    name: 'levels',
    initializer: '[]',
    shape: { kind: 'array', element: { kind: 'literal', valueType: 'number' } }
  })
  fields.push({ name: 'config', initializer: '{lit:true}', shape: { kind: 'object', fields: [fields[0]] } })
  const { source } = projectClassModule(ir)
  assert.ok(source.includes('levels: number[] = [];'))
  assert.ok(source.includes('config: {"lit": boolean} = {lit:true};'))
})
