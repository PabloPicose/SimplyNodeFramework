import assert from 'node:assert/strict';
import { test } from 'node:test';
import type { MarkMessage } from '../src/hooks/useProfilerSocket.ts';
import { filterMarks, markColor, markGroups } from '../src/markUtils.ts';

const event = (seq: number, kind: 'mark' | 'log', name: string, text: string): MarkMessage =>
  ({ seq, kind, ts: seq, wall: 0, tid: 1, text, ...(kind === 'mark' ? { cat: name } : { cat: 'a.cpp:1', level: name }) });
const all = [
  event(1, 'mark', 'Orders', 'paco'), event(2, 'mark', 'Pizzas', 'paco'), event(3, 'log', 'WARNING', 'paco is late'),
  event(4, 'mark', 'Orders', 'lola'), event(5, 'mark', 'WARNING', 'a category named like a level'),
];
const seqs = (marks: MarkMessage[]) => marks.map(m => m.seq);

test('events are chosen by category, level and text', () => {
  assert.deepEqual(seqs(filterMarks(all, '', {})), [1, 2, 3, 4, 5]);
  assert.deepEqual(seqs(filterMarks(all, '', { kind: 'mark' })), [1, 2, 4, 5]);
  assert.deepEqual(seqs(filterMarks(all, '', { kind: 'mark', name: 'Orders' })), [1, 4]);
  assert.deepEqual(seqs(filterMarks(all, 'PACO', { kind: 'mark', name: 'Orders' })), [1]);
  assert.deepEqual(seqs(filterMarks(all, '', { kind: 'log', name: 'WARNING' })), [3]);
});

test('the categories there are, with a colour each', () => {
  assert.deepEqual(markGroups(all), { mark: [['Orders', 2], ['Pizzas', 1], ['WARNING', 1]], log: [['WARNING', 1]] });
  assert.equal(markColor(all[0]), markColor(all[3]));
  assert.equal(new Set(all.slice(0, 3).map(markColor)).size, 3);
});
