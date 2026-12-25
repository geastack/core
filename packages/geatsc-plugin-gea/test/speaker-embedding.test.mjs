import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { runInNewContext } from 'node:vm'
import test from 'node:test'
import ts from 'typescript'

function runtime(name, host = {}) {
  const source = readFileSync(new URL('../../core/runtime/' + name + '.ts', import.meta.url), 'utf8')
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.CommonJS },
  })
  const exports = {}
  runInNewContext(outputText, { exports, Uint8Array, ...host })
  return exports
}

function fakeHost() {
  const state = {
    running: false,
    status: 0,
    embedding: [],
    error: '',
    loadMs: 0,
    preprocessMs: 0,
    inferMs: 0,
    unloaded: 0,
    lastPartition: '',
    lastPcmLen: 0,
  }
  return {
    state,
    host: {
      available: () => true,
      running: () => state.running,
      start(partition, pcm) {
        if (state.running) return false
        state.running = true
        state.lastPartition = partition
        state.lastPcmLen = pcm.length
        return true
      },
      poll() {
        const s = state.status
        state.status = 0
        return s
      },
      embeddingLength: () => state.embedding.length,
      embeddingAt: (i) => state.embedding[i],
      lastError: () => state.error,
      lastLoadMs: () => state.loadMs,
      lastPreprocessMs: () => state.preprocessMs,
      lastInferMs: () => state.inferMs,
      unload() {
        state.unloaded++
      },
    },
  }
}

test('SpeakerEmbedding delegates start, poll and unload to the native facade', () => {
  const fake = fakeHost()
  const { SpeakerEmbedding } = runtime('speaker-embedding', { __gea_SpeakerEmbedding: fake.host })
  assert.equal(SpeakerEmbedding.available(), true)
  assert.equal(SpeakerEmbedding.running(), false)
  assert.equal(SpeakerEmbedding.start('', Uint8Array.of(1, 2)), false)
  assert.equal(SpeakerEmbedding.start('model', new Uint8Array(0)), false)
  assert.equal(SpeakerEmbedding.start('model', Uint8Array.of(1, 2, 3, 4)), true)
  assert.equal(fake.state.lastPartition, 'model')
  assert.equal(fake.state.lastPcmLen, 4)
  assert.equal(SpeakerEmbedding.running(), true)
  assert.equal(SpeakerEmbedding.poll(), null)

  fake.state.running = false
  fake.state.status = 1
  fake.state.embedding = [0.25, -0.5, 0.75]
  fake.state.loadMs = 420.5
  fake.state.preprocessMs = 15.2
  fake.state.inferMs = 385.0

  const ok = SpeakerEmbedding.poll()
  assert.deepEqual(
    { ...ok, embedding: [...ok.embedding] },
    {
      ok: true,
      embedding: [0.25, -0.5, 0.75],
      error: '',
      loadMs: 420.5,
      preprocessMs: 15.2,
      inferMs: 385.0,
    },
  )
  assert.equal(SpeakerEmbedding.poll(), null)

  fake.state.status = -1
  fake.state.error = 'partition_mmap_failed'
  const failed = SpeakerEmbedding.poll()
  assert.deepEqual(
    { ...failed, embedding: [...failed.embedding] },
    {
      ok: false,
      embedding: [],
      error: 'partition_mmap_failed',
      loadMs: 420.5,
      preprocessMs: 15.2,
      inferMs: 385.0,
    },
  )

  SpeakerEmbedding.unload()
  assert.equal(fake.state.unloaded, 1)
})

test('SpeakerEmbedding without a native facade reports unavailable and no-ops safely', () => {
  const { SpeakerEmbedding } = runtime('speaker-embedding')
  assert.equal(SpeakerEmbedding.available(), false)
  assert.equal(SpeakerEmbedding.running(), false)
  assert.equal(SpeakerEmbedding.start('model', Uint8Array.of(1, 2)), false)
  assert.equal(SpeakerEmbedding.poll(), null)
  SpeakerEmbedding.unload()
})
