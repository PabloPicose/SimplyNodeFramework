import assert from 'node:assert/strict';
import { test } from 'node:test';
import { SpanMatcher } from '../src/spanMatcher.ts';
import { SpanStats } from '../src/spanStats.ts';
import { rowsOf } from '../src/spanUtils.ts';

const ev = (ph: 'B' | 'E', d: number, ts: number, name = '', tid = 1) => ({ ph, d, ts, name, tid, cat: 'c' });

function match(events: ReturnType<typeof ev>[]) {
  const matcher = new SpanMatcher();
  return events.map(e => matcher.feed(e)).filter(s => s !== null).map(s => [s.begin.name, s.durationNs, s.selfNs]);
}

test('nested spans: self time excludes children', () => {
  assert.deepEqual(
    match([ev('B', 0, 0, 'a'), ev('B', 1, 10, 'b'), ev('E', 1, 40), ev('E', 0, 100)]),
    [['b', 30, 30], ['a', 100, 70]]);
});

test('threads do not mix', () => {
  assert.deepEqual(
    match([ev('B', 0, 0, 'a', 1), ev('B', 0, 5, 'b', 2), ev('E', 0, 10, '', 1), ev('E', 0, 25, '', 2)]),
    [['a', 10, 10], ['b', 20, 20]]);
});

test('a lost END only loses its own span', () => {
  assert.deepEqual(
    match([ev('B', 0, 0, 'a'), ev('B', 1, 10, 'lost'), ev('E', 0, 100), ev('B', 0, 200, 'next'), ev('E', 0, 250)]),
    [['a', 100, 100], ['next', 50, 50]]);
  assert.deepEqual(
    match([ev('B', 0, 0, 'lost'), ev('B', 0, 200, 'next'), ev('E', 0, 250)]),
    [['next', 50, 50]]);
});

test('a lost BEGIN only loses its own span', () => {
  assert.deepEqual(
    match([ev('B', 0, 0, 'a'), ev('E', 1, 50), ev('E', 0, 100), ev('E', 0, 120)]),
    [['a', 100, 100]]);
});

test('statistics', () => {
  const stats = new SpanStats();
  for (let i = 1; i <= 1000; i++) stats.feed([ev('B', 0, i * 1e6, 'f'), ev('E', 0, i * 1e6 + i * 100)]);
  const [s] = stats.snapshot();
  assert.equal(s.calls, 1000);
  assert.equal(s.totalNs, 100 * 500500);
  assert.equal(s.avgNs, 50050);
  assert.equal(s.maxNs, 100000);
  assert.ok(Math.abs(s.p99Ns - 99000) / 99000 < 0.02, `p99 ${s.p99Ns}`);
  stats.reset();
  assert.equal(stats.snapshot().length, 0);
});

test('time in the queue of a task', () => {
  const events = [ev('B', 0, 0, 'processing'), ev('B', 1, 10, 'task'), { ...ev('B', 1, 11), ph: 'Q' as const, ns: 700 },
    ev('B', 2, 12, 'mine'), ev('E', 2, 20), ev('E', 1, 30), { ...ev('B', 3, 31), ph: 'Q' as const, ns: 5 }, ev('E', 0, 40)];
  const matcher = new SpanMatcher();
  assert.deepEqual(events.map(e => matcher.feed(e)).filter(s => s !== null).map(s => [s.begin.name, s.queuedNs]),
    [['mine', undefined], ['task', 700], ['processing', undefined]]);
});

test('without the automatic bars, the others go up', () => {
  const bar = (name: string, depth: number, beginNs: number, endNs: number, cat = 'c', tid = 1) => ({ tid, cat, name, depth, beginNs, endNs });
  const spans = [bar('processing', 0, 0, 100, 'eventloop'), bar('slot', 1, 5, 90, 'snf'), bar('outer', 2, 10, 80), bar('inner', 3, 20, 30),
    bar('second', 3, 40, 50), bar('alone', 0, 120, 130), bar('other thread', 1, 25, 200, 'c', 2)];
  const names = (automatic: boolean) => [...rowsOf(spans, automatic)].map(([s, row]) => `${s.name} ${row}`).join();
  assert.equal(names(false), 'outer 0,inner 1,other thread 0,second 1,alone 0');
  assert.equal(names(true), 'processing 0,slot 1,outer 2,inner 3,second 3,alone 0,other thread 1');
});

test('working and waiting', () => {
  const cpu = (ph: 'B' | 'E', d: number, ts: number, used: number, name = '') => ({ ...ev(ph, d, ts, name), cpu: used });
  const events = [cpu('B', 0, 0, 1000, 'a'), cpu('B', 1, 10, 1005, 'b'), cpu('E', 1, 60, 1025), cpu('E', 0, 100, 1030)];
  const stats = new SpanStats();
  stats.feed(events);
  assert.deepEqual(stats.snapshot().map(s => [s.name, s.totalNs, s.cpuNs]), [['b', 50, 20], ['a', 100, 30]]);
  assert.equal(new SpanMatcher().feed(ev('E', 0, 5)), null);
  const old = new SpanStats();   // a recording without it
  old.feed([ev('B', 0, 0, 'a'), ev('E', 0, 100)]);
  assert.ok(Number.isNaN(old.snapshot()[0].cpuNs));
});
