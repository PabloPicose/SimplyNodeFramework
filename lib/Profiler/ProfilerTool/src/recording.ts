import type { MarkMessage, MemMessage, SpanMessage, SysMessage } from './hooks/useProfilerSocket';
import type { CompleteSpan } from './spanUtils';
import { halved, toPoint } from './counters.ts';
import type { Counters, CountersMessage } from './counters';
import type { SpanStat } from './spanStats';
import { MAX_SLOWEST, isFramework } from './spanUtils.ts';
import { SpanMatcher } from './spanMatcher.ts';
import { SpanStats } from './spanStats.ts';

// A file of a recording: one block, or the whole of it.
export interface RecordingSource {
  name: string;
  size: number;
  read(): AsyncIterable<Uint8Array>;
}

// A part of the time, in ms since the epoch.
export interface TimeRange {
  from: number;
  to: number;
}

export interface LoadProgress {
  file: string;
  doneBytes: number;
  totalBytes: number;
}

// Beyond these the oldest are forgotten, so that the browser does not run out of
// memory. A span takes about 32 bytes.
const MAX_SPANS = 10_000_000;
const MAX_MARKS = 100_000;
const MAX_SYS = 20_000;
const MAX_POINTS = 200_000;  // of each counter

// Columns that grow, much smaller than an array of objects.
class SpanColumns {
  count = 0;
  begin = new Float64Array(1024);
  duration = new Float64Array(1024);
  name = new Uint32Array(1024);
  tid = new Uint16Array(1024);
  depth = new Uint16Array(1024);
  cpu = new Float32Array(1024);  // NaN if unknown
  queued = new Float32Array(1024);  // NaN if it is not a task

  push(begin: number, duration: number, name: number, tid: number, depth: number, cpu: number, queued: number) {
    if (this.count === this.begin.length) this.resize(this.count * 2);
    const i = this.count++;
    this.begin[i] = begin;
    this.duration[i] = duration;
    this.name[i] = name;
    this.tid[i] = tid;
    this.depth[i] = depth;
    this.cpu[i] = cpu;
    this.queued[i] = queued;
  }

  dropFirst(n: number) {
    for (const c of [this.begin, this.duration, this.name, this.tid, this.depth, this.cpu, this.queued]) c.copyWithin(0, n, this.count);
    this.count -= n;
  }

  private resize(size: number) {
    const grow = <T extends Float64Array | Float32Array | Uint32Array | Uint16Array>(to: T, from: T): T => { to.set(from); return to; };
    this.begin = grow(new Float64Array(size), this.begin);
    this.duration = grow(new Float64Array(size), this.duration);
    this.name = grow(new Uint32Array(size), this.name);
    this.tid = grow(new Uint16Array(size), this.tid);
    this.depth = grow(new Uint16Array(size), this.depth);
    this.cpu = grow(new Float32Array(size), this.cpu);
    this.queued = grow(new Float32Array(size), this.queued);
  }
}

// Everything recorded, on one time line: every "ts" is in nanoseconds since the
// first block started, also across several runs of the application.
export class Recording {
  startWall = 0;      // ms since the epoch at ts 0
  endNs = 0;
  runs = 0;
  events = 0;
  dropped = 0;        // lost by the application
  forgottenSpans = 0; // did not fit here
  forgottenMarks = 0;
  threadNames: Record<string, string> = {};
  threadAbout: Record<string, string[]> = {};
  marks: MarkMessage[] = [];
  mem: MemMessage[] = [];
  sys: SysMessage[] = [];
  counters: Counters = {};
  stats: SpanStat[] = [];

  private spans = new SpanColumns();
  private names: { cat: string; name: string }[] = [];
  private nameIds = new Map<string, number>();
  private threadIds = new Map<string, number>();
  private spanStats = new SpanStats();
  private matcher = new SpanMatcher();
  private session: number | null = null;
  private offsetNs = 0;
  private lastSeq = 0;
  private maxSpans: number;
  private range: TimeRange;
  private lastNs = 0;         // of the last thing read, also out of the range
  private countedSession: number | null = null;

  // Of what it is given, it keeps what happened within `range`.
  constructor(maxSpans = MAX_SPANS, range: TimeRange = { from: -Infinity, to: Infinity }) {
    this.maxSpans = maxSpans;
    this.range = range;
  }

  get empty() { return this.runs === 0; }

  // One line of a file, already parsed. The files go from oldest to newest.
  feed(m: { type?: string; ph?: string }) {
    if (m.ph !== undefined) this.feedSpan(m as SpanMessage);
    else if (m.type === 'recording') this.feedHeader(m as unknown as { session: number; wall: number; ts: number });
    else if (this.session === null) throw new Error('not a recording of SNFProfiler');
    else if (m.type === 'threads') {
      for (const [tid, name] of Object.entries((m as unknown as { names: Record<string, string> }).names))
        this.threadNames[this.thread(Number(tid))] = name;
      for (const [tid, lines] of Object.entries((m as unknown as { about?: Record<string, string[]> }).about ?? {}))
        this.threadAbout[this.thread(Number(tid))] = lines;
    } else if (m.type === 'marks') this.feedMarks((m as unknown as { events: MarkMessage[] }).events);
    else if (m.type === 'mem') {
      const mem = m as unknown as MemMessage;
      if (this.within(mem.ts)) this.mem.push({ ...mem, ts: this.time(mem.ts) });
    } else if (m.type === 'sys') {
      const sys = m as unknown as SysMessage;
      if (!this.within(sys.ts)) return;
      const threads = sys.threads && Object.fromEntries(
        Object.entries(sys.threads).map(([tid, cpu]) => [this.thread(Number(tid)), cpu]));
      this.sys.push({ ...sys, threads, ts: this.time(sys.ts) });
      if (this.sys.length > MAX_SYS) this.sys = this.sys.filter((_, i) => i % 2 === 0);
    } else if (m.type === 'counters') this.feedCounters(m as unknown as CountersMessage);
    else if (m.type === 'dropped' && this.inRange(this.lastNs)) this.dropped += (m as unknown as { events: number }).events;
  }

  finish() {
    for (const name of Object.keys(this.counters)) if (!this.counters[name].some(p => !Number.isNaN(p.v))) delete this.counters[name];
    this.stats = this.spanStats.snapshot();
  }

  // The spans that touch [from, to]. If there are more than `max`, the longest.
  // `automatic`: also those that SNF adds by itself.
  spansIn(from: number, to: number, max: number, automatic = true): { spans: CompleteSpan[]; total: number } {
    const { begin, duration, name, count } = this.spans;
    const wanted = this.names.map(n => automatic || !isFramework(n.cat));
    const inside = (i: number) => wanted[name[i]] && begin[i] <= to && begin[i] + duration[i] >= from;
    // Count them by duration, 4 buckets per power of two, to find where to cut.
    const bucketOf = (i: number) => duration[i] < 1 ? 0 : 1 + Math.floor(Math.log2(duration[i]) * 4);
    const buckets = new Float64Array(260);
    let total = 0;
    for (let i = 0; i < count; i++) if (inside(i)) { total++; buckets[bucketOf(i)]++; }

    let cut = 0;       // buckets above it go whole
    let fromCut = max; // how many of the bucket `cut` fit
    if (total > max) {
      let left = max;
      for (cut = buckets.length - 1; cut > 0 && buckets[cut] <= left; cut--) left -= buckets[cut];
      fromCut = left;
    }
    const spans: CompleteSpan[] = [];
    for (let i = 0; i < count; i++) {
      if (!inside(i)) continue;
      if (total > max) {
        const bucket = bucketOf(i);
        if (bucket < cut || (bucket === cut && fromCut-- <= 0)) continue;
      }
      spans.push(this.span(i));
    }
    return { spans, total };
  }

  // Like slowestSpans(), without creating an object for every span.
  slowest(of: { cat: string; name: string } | null): CompleteSpan[] {
    const { duration, name, count } = this.spans;
    const wanted = this.names.map(n => of ? n.cat === of.cat && n.name === of.name : !isFramework(n.cat));
    const top: number[] = [];  // indexes, the longest first
    for (let i = 0; i < count; i++) {
      if (!wanted[name[i]]) continue;
      if (top.length === MAX_SLOWEST && duration[i] <= duration[top[top.length - 1]]) continue;
      let at = top.length;
      while (at > 0 && duration[top[at - 1]] < duration[i]) at--;
      top.splice(at, 0, i);
      if (top.length > MAX_SLOWEST) top.pop();
    }
    return top.map(i => this.span(i));
  }

  private span(i: number): CompleteSpan {
    const { begin, duration, name, tid, depth, cpu, queued } = this.spans;
    return {
      tid: tid[i], ...this.names[name[i]], depth: depth[i], beginNs: begin[i], endNs: begin[i] + duration[i],
      cpuNs: Number.isNaN(cpu[i]) ? undefined : Math.min(cpu[i], duration[i]),
      queuedNs: Number.isNaN(queued[i]) ? undefined : queued[i],
    };
  }

  private feedHeader(header: { session: number; wall: number; ts: number }) {
    if (this.session === null) this.startWall = Math.max(header.wall, this.range.from);
    if (this.session !== header.session) {
      // Another run: its clock, its threads and its sequence numbers are its own.
      this.endCounters();
      this.session = header.session;
      this.offsetNs = (header.wall - this.startWall) * 1e6 - header.ts;
      this.matcher = new SpanMatcher();
      this.lastSeq = 0;
    }
    if (this.within(header.ts)) this.time(header.ts);
  }

  private feedSpan(m: SpanMessage) {
    if (this.session === null) throw new Error('not a recording of SNFProfiler');
    const inside = this.within(m.ts);
    if (inside) this.events++;
    const span = this.matcher.feed(m);
    // One that crosses a border of the range belongs to it.
    if (!span || (!inside && !this.crosses(span.begin.ts, m.ts))) return;
    this.spanStats.add(span);
    const { cat, name, d } = span.begin;
    const key = `${cat}\0${name}`;
    let id = this.nameIds.get(key);
    if (id === undefined) {
      id = this.names.push({ cat, name }) - 1;
      this.nameIds.set(key, id);
    }
    if (this.spans.count >= this.maxSpans) {
      const old = Math.ceil(this.maxSpans / 10);
      this.spans.dropFirst(old);
      this.forgottenSpans += old;
    }
    this.time(m.ts);
    this.spans.push(span.begin.ts + this.offsetNs, span.durationNs, id, this.thread(m.tid), d ?? 0, span.cpuNs ?? NaN, span.queuedNs ?? NaN);
  }

  private feedMarks(events: MarkMessage[]) {
    for (const m of events) {
      if (m.seq <= this.lastSeq) continue;
      this.lastSeq = m.seq;
      if (!this.within(m.ts)) continue;
      this.marks.push({ ...m, ts: this.time(m.ts), tid: this.thread(m.tid), seq: this.forgottenMarks + this.marks.length + 1 });
    }
    if (this.marks.length > MAX_MARKS * 1.1) {
      const old = this.marks.length - MAX_MARKS;
      this.marks.splice(0, old);
      this.forgottenMarks += old;
    }
  }

  private feedCounters(m: CountersMessage) {
    for (const p of m.points) {
      const point = { ...toPoint(p), ts: p.ts + this.offsetNs };
      const points = this.counters[p.name] ??= [];
      const last = points[points.length - 1];
      // Every file starts repeating the last point of each.
      if (last && point.ts <= last.ts) continue;
      if (this.inRange(point.ts)) points.push(point);
      // Of what was before the range, only the value it starts with.
      else if (point.ts < 0) points.splice(0, points.length, point);
      if (points.length > MAX_POINTS) this.counters[p.name] = halved(points);
    }
  }

  // The value of a counter does not go on when the application ends.
  private endCounters() {
    if (this.lastNs < 0) {  // it ended before the range: nothing of it is seen
      this.counters = {};
      return;
    }
    for (const points of Object.values(this.counters)) {
      const last = points[points.length - 1];
      if (last && !Number.isNaN(last.v) && this.lastNs > last.ts) points.push({ ts: this.lastNs, v: NaN, lo: NaN, hi: NaN });
    }
  }

  private time(ts: number): number {
    const t = ts + this.offsetNs;
    const end = Math.min(t, this.lastWanted());
    if (end > this.endNs) this.endNs = end;
    return t;
  }

  private lastWanted() { return (this.range.to - this.startWall) * 1e6; }

  private inRange(ns: number) { return this.range.from === -Infinity || (ns >= 0 && ns <= this.lastWanted()); }

  // Whether to keep what happened at `ts`. The runs without anything inside do not count.
  private within(ts: number): boolean {
    this.lastNs = ts + this.offsetNs;
    if (!this.inRange(this.lastNs)) return false;
    if (this.countedSession !== this.session) {
      this.countedSession = this.session;
      this.runs++;
    }
    return true;
  }

  private crosses(begin: number, end: number): boolean {
    return begin + this.offsetNs <= this.lastWanted() && end + this.offsetNs >= 0;
  }

  // The system reuses thread ids, so they only mean something within a run.
  private thread(tid: number): number {
    const key = `${this.session}:${tid}`;
    let id = this.threadIds.get(key);
    if (id === undefined) {
      id = this.threadIds.size;
      this.threadIds.set(key, id);
    }
    return id;
  }
}

export async function loadRecording(
  sources: RecordingSource[],
  onProgress: (p: LoadProgress) => void = () => {},
  signal?: AbortSignal,
  range?: TimeRange,
): Promise<Recording> {
  // The names carry the start time; "-10" goes after "-9".
  const files = [...sources].sort((a, b) => a.name.localeCompare(b.name, 'en', { numeric: true }));
  const totalBytes = files.reduce((sum, f) => sum + f.size, 0);
  const recording = new Recording(MAX_SPANS, range);
  let doneBytes = 0;

  for (const file of files) {
    const counted = async function* () {
      for await (const chunk of file.read()) {
        signal?.throwIfAborted();
        doneBytes += chunk.length;
        onProgress({ file: file.name, doneBytes, totalBytes });
        yield chunk;
      }
    };
    let first = true;
    for await (const line of lines(plain(counted()))) {
      let message;
      try {
        message = JSON.parse(line);
      } catch {
        if (first) throw new Error(`${file.name} is not a recording of SNFProfiler`);
        continue;  // the end of a file still being written
      }
      if (first && message?.type !== 'recording') throw new Error(`${file.name} is not a recording of SNFProfiler`);
      first = false;
      recording.feed(message);
    }
  }
  if (recording.empty) throw new Error(range ? 'Nothing was recorded in that time' : 'The recording is empty');
  recording.finish();
  return recording;
}

async function* lines(chunks: AsyncIterable<Uint8Array>): AsyncIterable<string> {
  const decoder = new TextDecoder();
  let rest = '';
  for await (const chunk of chunks) {
    const parts = (rest + decoder.decode(chunk, { stream: true })).split('\n');
    rest = parts.pop()!;
    yield* parts;
  }
  if (rest) yield rest;
}

// Decompresses if the content is gzip, whatever the name says.
async function* plain(chunks: AsyncIterable<Uint8Array>): AsyncIterable<Uint8Array> {
  const input = chunks[Symbol.asyncIterator]();
  const first = await input.next();
  if (first.done) return;
  if (first.value[0] !== 0x1f || first.value[1] !== 0x8b) {
    yield first.value;
    for (let next = await input.next(); !next.done; next = await input.next()) yield next.value;
    return;
  }

  const gunzip = new DecompressionStream('gzip');
  const writer = gunzip.writable.getWriter();
  let inputError: unknown;
  const feeding = (async () => {
    try {
      for (let next: IteratorResult<Uint8Array> = first; !next.done; next = await input.next())
        await writer.write(next.value as Uint8Array<ArrayBuffer>);
      // A file without its end (still being written, or after a crash) makes
      // close() fail and discards what nobody has read yet: wait until it is read.
      await writer.ready;
    } catch (error) {
      inputError = error;
    }
    await writer.close().catch(() => {});
  })();
  const reader = gunzip.readable.getReader();
  try {
    for (let next = await reader.read(); !next.done; next = await reader.read()) yield next.value;
  } catch {
    // Truncated: everything before was delivered.
  }
  await feeding;
  if (inputError) throw inputError;
}

// ── Where recordings come from ───────────────────────────────────────────────

export function fromFile(file: File): RecordingSource {
  return {
    name: file.name,
    size: file.size,
    async *read() {
      const reader = file.stream().getReader();
      for (let next = await reader.read(); !next.done; next = await reader.read()) yield next.value;
    },
  };
}

// "trace-20261223T221500123Z-1.json.gz" -> when it starts, in ms since the epoch.
// A recording without limits has no date in its name.
export function startOf(name: string): number | null {
  const m = /-(\d{4})(\d\d)(\d\d)T(\d\d)(\d\d)(\d\d)(\d{3})Z-\d+\.[^.]+(\.gz)?$/.exec(name);
  if (!m) return null;
  const [y, mo, d, h, mi, s, ms] = m.slice(1, 8).map(Number);
  return Date.UTC(y, mo - 1, d, h, mi, s, ms);
}

// The files that may have something of that time. Each one lasts until the next starts.
export function filesOf<T extends { name: string }>(files: T[], range: TimeRange): T[] {
  const starts = files.map(f => startOf(f.name));
  const sorted = starts.filter(s => s !== null).sort((a, b) => a - b);
  return files.filter((_, i) => {
    const start = starts[i];
    if (start === null) return true;
    const end = sorted.find(s => s > start) ?? Infinity;
    return start <= range.to && end >= range.from;
  });
}

export interface ServerRecordings {
  started: number;  // this run, in ms since the epoch
  now: number;      // the clock of that computer, which may not be that of this one
  files: RecordingSource[];
}

// The recordings of the application that serves this page, earlier runs included.
export async function listServerRecordings(): Promise<ServerRecordings> {
  const response = await fetch('/recordings');
  if (!response.ok) throw new Error(`The application answered ${response.status}`);
  const { started, now, files } = await response.json() as { started: number; now: number; files: { name: string; size: number }[] };
  return { started, now, files: files.map(({ name, size }) => ({
    name,
    size,
    async *read() {
      for (let offset = 0; ;) {
        const piece = await fetch(`/recordings/file?name=${encodeURIComponent(name)}&offset=${offset}`);
        if (piece.status === 404) return;  // deleted meanwhile by the limits
        if (!piece.ok) throw new Error(`Cannot read ${name}: ${piece.status}`);
        const bytes = new Uint8Array(await piece.arrayBuffer());
        if (bytes.length === 0) return;
        offset += bytes.length;
        yield bytes;
      }
    },
  })) };
}

// At most `max` samples of [from, to], keeping the peaks, plus the neighbours of
// the range so that lines reach its borders.
export function samplesIn<T extends { ts: number }>(
  samples: T[], from: number, to: number, max: number, value: (s: T) => number,
): T[] {
  const lower = (ts: number) => {
    let lo = 0, hi = samples.length;
    while (lo < hi) { const mid = (lo + hi) >> 1; if (samples[mid].ts < ts) lo = mid + 1; else hi = mid; }
    return lo;
  };
  const part = samples.slice(Math.max(0, lower(from) - 1), lower(to) + 1);
  if (part.length <= max) return part;
  const size = part.length / max;
  return Array.from({ length: max }, (_, k) =>
    part.slice(Math.floor(k * size), Math.floor((k + 1) * size)).reduce((a, b) => value(b) > value(a) ? b : a));
}
