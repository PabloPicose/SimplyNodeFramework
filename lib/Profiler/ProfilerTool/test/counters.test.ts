import assert from 'node:assert/strict';
import { test } from 'node:test';
import { fmtCount, halved, indexAt, pointsIn, stepPath } from '../src/counters.ts';
import { Recording } from '../src/recording.ts';

const at = (ts: number, v: number, lo = v, hi = v) => ({ ts, v, lo, hi });
const id = (v: number) => v;

test('the value goes on until the next point', () => {
  const points = [at(10, 1), at(20, 5, 1, 9), at(30, 2)];
  assert.deepEqual([5, 10, 19, 20, 99].map(ts => indexAt(points, ts)), [-1, 0, 0, 1, 2]);
  assert.deepEqual(pointsIn(points, 15, 25, 100), points.slice(0, 2));
  assert.equal(stepPath(points, 40, id, id),
    'M10.0,1.0V1.0V1.0H20.0V1.0V9.0V5.0H30.0V2.0V2.0V2.0H40.0');
  assert.equal(stepPath([at(1, 1), at(3, NaN), at(5, 2)], 6, id, id), 'M1.0,1.0V1.0V1.0H3.0M5.0,2.0V2.0V2.0H6.0');
});

test('fewer points keep the extremes', () => {
  const points = Array.from({ length: 1001 }, (_, i) => at(i, i === 500 ? 99 : i === 700 ? -7 : i % 3));
  const less = pointsIn(points, 0.5, 2000, 50);
  assert.ok(less.length <= 50);
  assert.equal(Math.max(...less.map(p => p.hi)), 99);
  assert.equal(Math.min(...less.map(p => p.lo)), -7);
  assert.deepEqual([less.at(-1)!.ts, less.at(-1)!.v], [1000, 1000 % 3]);
  assert.equal(halved([at(1, 1), at(2, NaN), at(3, 4), at(4, 2)]).length, 3);
});

test('numbers', () => {
  assert.deepEqual([3, 1234567, 2.5, 0.01234, -4].map(fmtCount), ['3', '1,234,567', '2.5', '0.0123', '-4']);
});

const header = (session: number, wall: number, ts: number) => ({ type: 'recording', session, wall, ts });
const counters = (...points: [number, number][]) => ({ type: 'counters', points: points.map(([ts, v]) => ({ name: 'n', ts, v })) });

test('counters of a recording: repeated points, runs and ranges', () => {
  const feed = (r: Recording) => {
    for (const m of [
      header(1, 1000, 0), counters([1e6, 1]), counters([5e6, 2]), header(1, 1010, 10e6), counters([5e6, 2]), counters([12e6, 3]),
      { type: 'mem', ts: 15e6, live: 0, bytes: 0, peak: 0 }, header(2, 2000, 0), counters([1e6, 7]),
    ]) r.feed(m);
    r.finish();
    return r.counters.n?.map(p => [p.ts / 1e6, p.v]);
  };
  assert.deepEqual(feed(new Recording()), [[1, 1], [5, 2], [12, 3], [15, NaN], [1001, 7]]);
  // From ms 8 to 13 of the first run: it had 2 at the start.
  assert.deepEqual(feed(new Recording(100, { from: 1008, to: 1013 }))?.slice(0, 2), [[-3, 2], [4, 3]]);
  // Only the second run.
  assert.deepEqual(feed(new Recording(100, { from: 1990, to: 3000 })), [[11, 7]]);
});
