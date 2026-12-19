// node --test src/bars.test.ts
import assert from 'node:assert/strict'
import { test } from 'node:test'
import { barFrom } from './bars.ts'

test('a bar back and forward, by the tempo', () => {
  assert.deepEqual([barFrom(5, -1, [], 120), barFrom(4.2, -1, [], 120), barFrom(4, 1, [], 120), barFrom(0.1, -1, [], 120)], [4, 2, 6, 0])
})

test('by the bars that were found', () => {
  const beats = [0.5, 1, 2.6, 3, 4.7].map((time_sec, i) => ({ time_sec, is_downbeat: i % 2 === 0 }))
  assert.deepEqual([barFrom(3.5, -1, beats, 120), barFrom(2.7, -1, beats, 120), barFrom(0.5, 1, beats, 120), barFrom(9, 1, beats, 120), barFrom(0.6, -1, beats, 120)],
    [2.6, 0.5, 2.6, 4.7, 0])
})
