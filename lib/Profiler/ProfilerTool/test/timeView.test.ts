import assert from 'node:assert/strict';
import { test } from 'node:test';
import { clampWindow, findPeak, moveAlong, rulerTicks, shortTime, zoomed } from '../src/timeView.ts';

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

test('a peak between two samples', () => {
  const samples = [mem(1, 10, 20), { ...mem(2, 10, 500), high: 500 }, { ...mem(3, 40, 500), high: 40 }];
  assert.deepEqual(findPeak(samples), { bytes: 500, ts: 2, known: true });
});

test('a peak before the first sample has no known moment', () => {
  assert.equal(findPeak([mem(1, 10, 500), mem(2, 10, 500)])!.known, false);
  assert.equal(findPeak([]), null);
});

test('moving a graph moves the other, and the narrow one stays inside the wide one', () => {
  const w = (from: number, to: number) => ({ from, to });
  assert.deepEqual(moveAlong(w(70, 100), w(95, 100), w(85, 90)), w(60, 90));
  assert.deepEqual(moveAlong(w(95, 100), w(70, 100), w(60, 90)), w(85, 90));
  // The wide one was at its limit and could not move as much.
  assert.deepEqual(moveAlong(w(0, 30), w(5, 10), w(50, 55)), w(45, 75));
  assert.deepEqual(moveAlong(w(0, 30), w(20, 25), w(28, 33)), w(8, 38));
  assert.deepEqual(moveAlong(w(0, 5), w(10, 40), w(20, 50)), w(20, 25));
});
