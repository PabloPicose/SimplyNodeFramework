import type { SpanMessage } from './hooks/useProfilerSocket';
import { SpanMatcher } from './spanMatcher.ts';

export interface CompleteSpan {
  tid: number;
  cat: string;
  name: string;
  beginNs: number;
  endNs: number;
  depth: number;
  cpuNs?: number;  // of that time, how much it was using the CPU
  queuedNs?: number;  // tasks: how long it waited for a thread before it began
}

export function buildSpans(msgs: SpanMessage[]): CompleteSpan[] {
  const matcher = new SpanMatcher();
  const complete: CompleteSpan[] = [];
  for (const m of msgs) {
    const span = matcher.feed(m);
    if (!span) continue;
    complete.push({
      tid: m.tid,
      cat: span.begin.cat,
      name: span.begin.name,
      beginNs: span.begin.ts,
      endNs: m.ts,
      depth: span.begin.d ?? 0,
      cpuNs: span.cpuNs,
      queuedNs: span.queuedNs,
    });
  }
  return complete;
}

export function fmtNs(ns: number): string {
  if (ns < 1_000) return `${ns} ns`;
  if (ns < 1_000_000) return `${(ns / 1_000).toFixed(2)} µs`;
  if (ns < 1_000_000_000) return `${(ns / 1_000_000).toFixed(2)} ms`;
  return `${(ns / 1_000_000_000).toFixed(3)} s`;
}

// Time using the CPU, and the rest, with their part of the total.
export function workAndWait(cpuNs: number, durationNs: number): { working: string; waiting: string } {
  const text = (ns: number) => `${fmtNs(Math.round(ns))} (${durationNs > 0 ? (100 * ns / durationNs).toFixed(0) : 0}%)`;
  return { working: text(cpuNs), waiting: text(durationNs - cpuNs) };
}

export function spanColor(cat: string, name: string): string {
  let h = 0;
  const s = cat + name;
  for (let i = 0; i < s.length; i++) h = (h * 31 + s.charCodeAt(i)) >>> 0;
  return `hsl(${h % 360},55%,52%)`;
}

export function spanKey(s: CompleteSpan): string {
  return `${s.tid}:${s.beginNs}:${s.endNs}:${s.name}`;
}

// How many of the slowest calls to offer.
export const MAX_SLOWEST = 50;

// Work of the framework around the code of the application, not that code.
export function isFramework(cat: string): boolean {
  return cat === 'eventloop' || cat === 'snf';
}

// In which row of its thread to draw each bar. Without the automatic ones, those of
// the application go up to take their place.
export function rowsOf(spans: CompleteSpan[], automatic: boolean): Map<CompleteSpan, number> {
  if (automatic) return new Map(spans.map(s => [s, s.depth]));
  const rows = new Map<CompleteSpan, number>();
  const open = new Map<number, CompleteSpan[]>();
  const mine = spans.filter(s => !isFramework(s.cat)).sort((a, b) => a.beginNs - b.beginNs || a.depth - b.depth);
  for (const s of mine) {
    let around = open.get(s.tid);
    if (!around) open.set(s.tid, around = []);
    while (around.length && around[around.length - 1].depth >= s.depth) around.pop();
    while (around.length && around[around.length - 1].endNs < s.endNs) around.pop();
    rows.set(s, around.length);
    around.push(s);
  }
  return rows;
}

// The longest calls to `of`, or of all the application, the longest first.
export function slowestSpans(spans: CompleteSpan[], of: { cat: string; name: string } | null): CompleteSpan[] {
  return spans
    .filter(s => of ? s.cat === of.cat && s.name === of.name : !isFramework(s.cat))
    .sort((a, b) => (b.endNs - b.beginNs) - (a.endNs - a.beginNs))
    .slice(0, MAX_SLOWEST);
}

// Explains the names that SNF adds by itself; the others are of the application.
export function describeSpan(cat: string, name: string): string {
  if (cat === 'eventloop' && name === 'processing')
    return 'Added by SNF: one turn of the EventLoop of a thread, attending timers, sockets and signals. The time asleep is not counted.';
  if (cat === 'snf' && name === 'timer')
    return 'Added by SNF: a Timer fired, and this is what its slots took. Put TRACE_EVENT inside them to see here which one it is.';
  if (cat === 'snf' && name === 'task')
    return 'Added by SNF: a task given to a TaskPool or ThreadPool with start(). Put TRACE_EVENT inside it to see here which one it is.';
  if (cat === 'snf' && name === 'slot')
    return 'Added by SNF: a slot, or a then(), that was queued to run in the thread of its receiver. The ones called directly by emit() are not here. Put TRACE_EVENT inside it to see here which one it is.';
  if (cat === 'snf' && name === 'job')
    return 'Added by SNF: work given to a SqlConnectionPool with submit(), with the time to open its connection. If it is long in the queue, there are too few connections or the jobs take too long.';
  if (cat === 'sql' && name === 'query')
    return 'Added by SNF: a query sent to the database, until it answered. Its text is not kept, as it may have private data. Put TRACE_EVENT around it to know which one it is.';
  if (cat === 'sql' && name === 'first row')
    return 'Added by SNF: SQLite looking for the first row of a SELECT, in the first call to next(). The rest of the rows are not measured.';
  return `Measured in your code with TRACE_EVENT("${cat}", "${name}")`;
}
