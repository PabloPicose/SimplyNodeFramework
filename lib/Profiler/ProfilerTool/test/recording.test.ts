import assert from 'node:assert/strict';
import { test } from 'node:test';
import { gzipSync } from 'node:zlib';
import { threadCpu } from '../src/threads.ts';
import { slowestSpans } from '../src/spanUtils.ts';
import { Recording, filesOf, loadRecording, samplesIn } from '../src/recording.ts';

const json = (...messages: object[]) => messages.map(m => JSON.stringify(m) + '\n').join('');
const header = (session: number, wall: number, ts: number) => ({ type: 'recording', version: 1, session, wall, ts });
const B = (ts: number, name: string, d = 0, tid = 7) => ({ ph: 'B', cat: 'c', name, ts, tid, d });
const E = (ts: number, d = 0, tid = 7) => ({ ph: 'E', cat: 'c', name: '', ts, tid, d });
const mark = (seq: number, ts: number, text: string) =>
  ({ type: 'marks', dropped: 0, events: [{ kind: 'mark', seq, ts, wall: 0, tid: 7, cat: 'm', text }] });

function source(name: string, content: string | Uint8Array, chunk = 7) {
  const bytes = typeof content === 'string' ? new TextEncoder().encode(content) : content;
  return {
    name, size: bytes.length,
    async *read() { for (let i = 0; i < bytes.length; i += chunk) yield bytes.slice(i, i + chunk); },
  };
}

test('a span that crosses two blocks, given in any order', async () => {
  const r = await loadRecording([
    source('t-20260101T000000000Z-10.json', json(header(1, 1001, 2_000_000), E(2_500_000))),
    source('t-20260101T000000000Z-9.json', json(header(1, 1000, 1_000_000), B(1_500_000, 'work'))),
  ]);
  assert.deepEqual(r.spansIn(0, 1e9, 10).spans.map(s => [s.name, s.beginNs, s.endNs]), [['work', 500_000, 1_500_000]]);
  assert.equal(r.runs, 1);
});

test('several runs share one time line, not their threads', async () => {
  const r = await loadRecording([
    source('t-1.json', json(header(1, 1000, 5_000_000), { type: 'threads', names: { 7: 'main' } },
      B(5_000_000, 'a'), E(6_000_000), mark(1, 5_000_000, 'first'))),
    // The machine was restarted: the clock went back.
    source('t-2.json', json(header(2, 3000, 100), { type: 'threads', names: { 7: 'other' } },
      B(100, 'b'), E(1_000_100), mark(1, 100, 'second'))),
  ]);
  const spans = r.spansIn(0, 1e12, 10).spans;
  assert.deepEqual(spans.map(s => [s.name, s.beginNs, r.threadNames[s.tid]]), [['a', 0, 'main'], ['b', 2e9, 'other']]);
  assert.deepEqual(r.marks.map(m => [m.text, m.ts, m.seq]), [['first', 0, 1], ['second', 2e9, 2]]);
  assert.equal(r.runs, 2);
  assert.equal(r.startWall, 1000);
});

test('gzip, complete and cut short', async () => {
  const many = json(header(1, 0, 0), ...Array.from({ length: 20000 }, (_, i) => [B(i * 10, `f${i % 50}`), E(i * 10 + 5)]).flat());
  const zipped = gzipSync(many);
  const whole = await loadRecording([source('t.json.gz', zipped, 1000)]);
  assert.equal(whole.events, 40000);
  const cut = await loadRecording([source('t.json.gz', zipped.subarray(0, zipped.length / 2), 1000)]);
  assert.ok(cut.events > 15000 && cut.events < 25000, `${cut.events}`);
});

test('text split in the middle of a character', async () => {
  const r = await loadRecording([source('t.json', json(header(1, 0, 0), mark(1, 5, 'señal €')), 1)]);
  assert.equal(r.marks[0].text, 'señal €');
});

test('a last line half written is ignored; other files are refused', async () => {
  const r = await loadRecording([source('t.json', json(header(1, 0, 0), B(1, 'a'), E(2)) + '{"ph":"B","ca')]);
  assert.equal(r.events, 2);
  await assert.rejects(loadRecording([source('x.json', '{"a":1}\n')]), /x\.json is not a recording/);
  await assert.rejects(loadRecording([source('x.txt', 'hello\n')]), /x\.txt is not a recording/);
  await assert.rejects(loadRecording([source('x.json', '')]), /empty/);
});

test('with too many spans, the longest are shown', async () => {
  const lines: object[] = [header(1, 0, 0)];
  for (let i = 0; i < 1000; i++) lines.push(B(i * 1000, i % 100 === 0 ? 'long' : 'short'), E(i * 1000 + (i % 100 === 0 ? 900 : 10)));
  const r = await loadRecording([source('t.json', json(...lines), 4096)]);
  const { spans, total } = r.spansIn(0, 1e9, 15);
  assert.equal(total, 1000);
  assert.equal(spans.length, 15);
  assert.equal(spans.filter(s => s.name === 'long').length, 10);
  assert.equal(r.spansIn(5000, 7000, 100).total, 3);
});

test('the oldest spans are forgotten when they do not fit', () => {
  const r = new Recording(100);
  r.feed(header(1, 0, 0));
  for (let i = 0; i < 150; i++) { r.feed(B(i * 10, 'f')); r.feed(E(i * 10 + 5)); }
  r.finish();
  const { spans } = r.spansIn(0, 1e9, 1000);
  assert.equal(spans.length + r.forgottenSpans, 150);
  assert.ok(spans.length <= 100);
  assert.equal(spans.at(-1)!.beginNs, 1490);
  assert.equal(r.stats[0].calls, 150);  // the statistics keep them all
});

test('samples keep the peaks', () => {
  const samples = Array.from({ length: 1000 }, (_, i) => ({ ts: i, v: i === 555 ? 100 : 1 }));
  const some = samplesIn(samples, 100, 900, 50, s => s.v);
  assert.equal(some.length, 50);
  assert.ok(some.some(s => s.v === 100));
  assert.deepEqual(samplesIn(samples, 10, 12, 50, s => s.v).map(s => s.ts), [9, 10, 11, 12].slice(0, 4));
});

test('the slowest calls, of a name or of the application', async () => {
  const lines: object[] = [header(1, 0, 0)];
  for (let i = 0; i < 200; i++) lines.push(B(i * 1000, i % 2 ? 'a' : 'b'), E(i * 1000 + 1 + (i * 37) % 200));
  lines.push({ ...B(500000, 'processing'), cat: 'eventloop' }, { ...E(600000), cat: 'eventloop' });
  const r = await loadRecording([source('t.json', json(...lines), 4096)]);
  const all = r.spansIn(0, 1e9, 1000).spans;
  for (const wanted of [null, { cat: 'c', name: 'a' }]) {
    const times = (spans: { beginNs: number; endNs: number }[]) => spans.map(s => s.endNs - s.beginNs);
    assert.deepEqual(times(r.slowest(wanted)), times(slowestSpans(all, wanted)));
    assert.equal(r.slowest(wanted).length, 50);
  }
  assert.equal(r.slowest(null)[0].endNs - r.slowest(null)[0].beginNs, 200);
});

test('the CPU and the description of a thread stay with it', async () => {
  const r = await loadRecording([source('t-1.json', json(header(1, 1000, 0),
    { type: 'threads', names: { 7: 'main' }, about: { 7: ['Does this'] } },
    ...[0.5, 0.1, 0.3].map((cpu, i) => ({ type: 'sys', ts: (i + 1) * 5e8, cpu: [], ram_used: 0, ram_free: 0, net: {}, threads: { 7: cpu } }))))]);
  const tid = Number(Object.keys(r.threadNames)[0]);
  assert.deepEqual(r.threadAbout[tid], ['Does this']);
  const used = (from: number, to: number) => threadCpu(r.sys, from, to).get(tid)?.toFixed(2);
  assert.equal(used(6e8, 1.4e9), '0.20');
  assert.equal(used(6e8, 7e8), '0.10');   // shorter than the time between samples
  assert.equal(used(9e9, 10e9), undefined);
});

test('the bars of a recording tell working from waiting, if it has it', async () => {
  const r = await loadRecording([source('t-1.json', json(header(1, 1000, 0),
    { ...B(100, 'new'), cpu: 5000 }, { ...E(1100), cpu: 5250 }, B(2000, 'old'), E(3000)))]);
  assert.deepEqual(r.spansIn(0, 1e9, 10).spans.map(s => [s.name, s.cpuNs]), [['new', 250], ['old', undefined]]);
});

test('only a part of the time', async () => {
  const mem = (ts: number) => ({ type: 'mem', ts, live: 1, bytes: 1, peak: 1 });
  const s = 1e9;
  const files = [
    source('t-20260101T000000000Z-1.json', json(header(1, Date.UTC(2026, 0, 1), 0),
      B(1 * s, 'before'), E(2 * s), mem(2 * s), B(9 * s, 'crosses'), mark(1, 9.5 * s, 'early'))),
    source('t-20260101T000010000Z-2.json', json(header(1, Date.UTC(2026, 0, 1, 0, 0, 10), 10 * s),
      E(11 * s), B(12 * s, 'inside'), E(13 * s), mark(2, 13 * s, 'wanted'), mem(13 * s), B(14 * s, 'long'), E(18 * s),
      B(19 * s, 'after'), E(20 * s), mark(3, 19 * s, 'late'))),
    source('t-20260101T000030000Z-3.json', json(header(2, Date.UTC(2026, 0, 1, 0, 0, 30), 5), B(6, 'other'), E(7))),
  ];
  const from = Date.UTC(2026, 0, 1, 0, 0, 10), to = from + 5000;
  const range = { from, to };
  assert.deepEqual(filesOf(files, { from: from + 1, to }).map(f => f.name), [files[1].name]);
  assert.equal(filesOf([{ name: 'whole.json' }], range).length, 1);
  const r = await loadRecording(files, () => {}, undefined, range);
  assert.equal(r.startWall, from);
  assert.equal(r.endNs, 5 * s);
  assert.deepEqual(r.spansIn(-1e12, 1e12, 10).spans.map(x => [x.name, x.beginNs]), [['crosses', -1 * s], ['inside', 2 * s], ['long', 4 * s]]);
  assert.deepEqual(r.marks.map(m => [m.text, m.ts, m.seq]), [['wanted', 3 * s, 1]]);
  assert.equal(r.mem.length, 1);
  assert.equal(r.runs, 1);
  await assert.rejects(loadRecording(files, () => {}, undefined, { from: from + 60_000, to: from + 70_000 }), /Nothing was recorded/);
});
