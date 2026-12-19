// node --test src/live.test.ts
import assert from 'node:assert/strict'
import { test } from 'node:test'
import { advice, extend, heardNow, judge, noTrail, surer } from './live.ts'
import type { Telemetry } from './telemetry.ts'

const notes = [{ pitch_midi: 64, start_sec: 1, duration_sec: 0.5 }, { pitch_midi: 67, start_sec: 1.5, duration_sec: 0.5 }]
const name = (p: number) => `n${p}`

test('a trail: the right note, another octave, a wrong note, and a new pass', () => {
  const t = noTrail()
  for (let s = 1; s < 1.35; s += 1 / 60) extend(t, [64.2], s, notes)
  for (let s = 1.65; s < 1.8; s += 1 / 60) extend(t, [55], s, notes)
  for (let s = 1.8; s < 1.95; s += 1 / 60) extend(t, [66], s, notes)
  assert.deepEqual(t.bands.map((b) => [b.p, b.right]), [[64, 'yes'], [55, 'octave'], [66, 'no']])
  assert.ok(t.bands[0].to - t.bands[0].from > 0.3 && t.line.length > 15 && t.line.every(([, m]) => m === 64.2))
  extend(t, [64, 60], 1, notes)
  assert.deepEqual(t.bands.map((b) => b.right), ['yes', 'no'])
  assert.equal(t.line.length, 0)
})

test('what to do about it', () => {
  assert.deepEqual([advice(64, [64], name), advice(62, [64], name), advice(65, [64], name), advice(52, [64], name), advice(88, [64], name), advice(60, [], name)],
    ['n64 ✓', 'n62 ↑ n64', 'n65 ↓ n64', 'n52, an octave low', 'n88, 2 octaves high', 'n60'])
  assert.equal(judge(60, []), 'no')
})

test('keys for MIDI, the microphone for the rest', () => {
  const t = { active_midi_notes: [{ note: 60 }], audio_input: { pitched: true, settled: true, midi_float: 61.9 } } as unknown as Telemetry
  assert.deepEqual([heardNow(t, 'midi'), heardNow(t, 'audio'), heardNow(null, 'midi')], [[60], [61.9], []])
  t.audio_input!.settled = false
  assert.deepEqual(heardNow(t, 'audio'), [])
})

test('unsure notes are left out, corrected ones never', () => {
  const n = [{ confidence: 0.2, source: 'x' }, { confidence: 0.2, source: 'human_edit' }, { confidence: 0.5, source: 'x' }]
  assert.deepEqual([surer(n, 0).length, surer(n, 0.5).length, surer(n, 0.6).length], [3, 2, 1])
})
