// What a counter (TRACE_COUNTER) did since its previous point: its last value, and the
// least and the most it had. NaN if it is not known from there on.
export interface CounterPoint {
  ts: number;
  v: number;
  lo: number;
  hi: number;
}

export type Counters = Record<string, CounterPoint[]>;

export interface CountersMessage {
  type: 'counters';
  points: { name: string; ts: number; v: number; lo?: number; hi?: number }[];
}

export function toPoint(m: CountersMessage['points'][number]): CounterPoint {
  return { ts: m.ts, v: m.v, lo: m.lo ?? m.v, hi: m.hi ?? m.v };
}

// Of the last point at `ts` or before, or -1.
export function indexAt(points: CounterPoint[], ts: number): number {
  let lo = 0, hi = points.length;
  while (lo < hi) { const mid = (lo + hi) >> 1; if (points[mid].ts <= ts) lo = mid + 1; else hi = mid; }
  return lo - 1;
}

function merged(points: CounterPoint[]): CounterPoint {
  const last = points[points.length - 1];
  return {
    ts: last.ts, v: last.v,
    lo: Math.min(...points.map(p => p.lo)), hi: Math.max(...points.map(p => p.hi)),
  };
}

// Half as many points, without losing the extremes. The gaps stay.
export function halved(points: CounterPoint[]): CounterPoint[] {
  const out: CounterPoint[] = [];
  for (let i = 0; i < points.length; i++) {
    const next = points[i + 1];
    if (next && !Number.isNaN(points[i].v) && !Number.isNaN(next.v)) { out.push(merged([points[i], next])); i++; }
    else out.push(points[i]);
  }
  return out;
}

// What to draw of [from, to]: also the point before, whose value goes on inside, and no
// more than about `max` points.
export function pointsIn(points: CounterPoint[], from: number, to: number, max: number): CounterPoint[] {
  let part = points.slice(Math.max(0, indexAt(points, from)), indexAt(points, to) + 1);
  while (part.length > max) {
    const less = halved(part.slice(1));  // the first one is out of the view: its extremes do not count
    if (less.length + 1 >= part.length) break;
    part = [part[0], ...less];
  }
  return part;
}

// The steps of the line, until `end`.
export function stepPath(points: CounterPoint[], end: number, x: (ts: number) => number, y: (v: number) => number): string {
  let path = '', open = false;
  const n = (v: number) => v.toFixed(1);
  for (const p of points) {
    const at = n(x(p.ts));
    if (open) path += `H${at}`;
    if (Number.isNaN(p.v)) { open = false; continue; }
    path += open ? `V${n(y(p.lo))}` : `M${at},${n(y(p.lo))}`;
    path += `V${n(y(p.hi))}V${n(y(p.v))}`;
    open = true;
  }
  return open ? `${path}H${n(x(end))}` : path;
}

export function fmtCount(v: number): string {
  return Math.abs(v) >= 1e15 ? v.toPrecision(3) : v.toLocaleString('en', { maximumSignificantDigits: Math.abs(v) < 1 ? 3 : 15, maximumFractionDigits: 2 });
}
