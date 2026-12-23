import assert from 'node:assert/strict';
import { test } from 'node:test';
import { clampWindow, findPeak, rulerTicks, shortTime, zoomed } from '../src/timeView.ts';

const limits = { from: 1e9, to: 11e9 };

test('a window stays inside the limits and keeps its width', () => {
  assert.deepEqual(clampWindow({ from: 0, to: 2e9 }, limits), { from: 1e9, to: 3e9 });
  assert.deepEqual(clampWindow({ from: 10e9, to: 12e9 }, limits), { from: 9e9, to: 11e9 });
  assert.deepEqual(clampWindow({ from: 0, to: 1e12 }, limits), limits);
  const tiny = clampWindow({ from: 5e9, to: 5e9 }, limits);
  assert.ok(tiny.to > tiny.from);
});

test('zooming keeps the anchor in its place', () => {
  assert.deepEqual(zoomed({ from: 0, to: 100 }, 0.5, 20), { from: 10, to: 60 });
});

test('the ruler uses round steps', () => {
  assert.deepEqual(rulerTicks(5e9, 550).map(shortTime), ['0 ns', '1 s', '2 s', '3 s', '4 s', '5 s']);
});

const mem = (ts: number, bytes: number, peak: number) => ({ type: 'mem' as const, ts, live: 1, bytes, peak });

test('the peak is where it grew for the last time', () => {
  assert.deepEqual(findPeak([mem(1, 10, 20), mem(2, 10, 500), mem(3, 10, 500)]), { bytes: 500, ts: 2, known: true });
});

test('a peak before the first sample has no known moment', () => {
  assert.equal(findPeak([mem(1, 10, 500), mem(2, 10, 500)])!.known, false);
  assert.equal(findPeak([]), null);
});
