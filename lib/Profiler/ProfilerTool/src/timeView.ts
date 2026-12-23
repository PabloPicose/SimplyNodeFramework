import type { MemMessage } from './hooks/useProfilerSocket';

// A part of the time line, in nanoseconds.
export interface TimeWindow {
  from: number;
  to: number;
}

// What a graph needs to show a part of the time and let the user move it.
export interface TimeControl {
  view: TimeWindow;
  limits: TimeWindow;               // what there is to see
  following: boolean;               // moves by itself with the newest data
  setView: (w: TimeWindow) => void;
  setWidth: (ns: number) => void;
  label: (ts: number) => string;    // says when `ts` was
}

const MIN_WIDTH = 1e4;  // 10 µs

// The same window, moved or narrowed to be inside the limits.
export function clampWindow(w: TimeWindow, limits: TimeWindow): TimeWindow {
  const width = Math.min(Math.max(w.to - w.from, MIN_WIDTH), Math.max(limits.to - limits.from, MIN_WIDTH));
  const from = Math.max(limits.from, Math.min(w.from, limits.to - width));
  return { from, to: from + width };
}

export function centered(ts: number, width: number): TimeWindow {
  return { from: ts - width / 2, to: ts + width / 2 };
}

// The window of a graph, after that of the other one goes from `before` to `after`:
// it moves as much, and the narrower one stays inside the wider one.
export function moveAlong(view: TimeWindow, before: TimeWindow, after: TimeWindow): TimeWindow {
  const move = (after.from + after.to - before.from - before.to) / 2;
  const from = view.from + move, to = view.to + move;
  // Room at each side: of `after` inside the view, or of the view inside `after`.
  const [a, b] = [after.from - from, after.to - to];
  const fix = to - from >= after.to - after.from
    ? Math.min(a, 0) + Math.max(b, 0)
    : Math.max(a, 0) + Math.min(b, 0);
  return { from: from + fix, to: to + fix };
}

// A span with room at both sides to see what was going on.
export function around(s: { beginNs: number; endNs: number }): TimeWindow {
  return centered((s.beginNs + s.endNs) / 2, Math.max((s.endNs - s.beginNs) * 4, MIN_WIDTH));
}

// Narrower (factor < 1) or wider, keeping `anchor` in its place.
export function zoomed(w: TimeWindow, factor: number, anchor: number): TimeWindow {
  return { from: anchor - (anchor - w.from) * factor, to: anchor + (w.to - anchor) * factor };
}

// Round distances from the start of the window, about one every 110 pixels.
export function rulerTicks(width: number, pixels: number): number[] {
  const rough = width / Math.max(pixels / 110, 1);
  const magnitude = 10 ** Math.floor(Math.log10(rough));
  const step = [1, 2, 5, 10].map(n => n * magnitude).find(n => n >= rough) ?? rough;
  return Array.from({ length: Math.floor(width / step) + 1 }, (_, i) => i * step);
}

// Without the zeros that say nothing: "1.5 s", "200 ms".
export function shortTime(ns: number): string {
  const [divisor, unit] = ns >= 1e9 ? [1e9, 's'] : ns >= 1e6 ? [1e6, 'ms'] : ns >= 1e3 ? [1e3, 'µs'] : [1, 'ns'];
  return `${Number((ns / divisor).toFixed(ns >= 1e10 ? 1 : 2))} ${unit}`;
}

export interface Peak {
  bytes: number;
  ts: number;
  known: boolean;  // false if it was before the first sample
}

// The most memory in use since the previous sample.
export function highest(s: MemMessage): number {
  return Math.max(s.bytes, s.high ?? 0);
}

// When the memory reached its maximum.
export function findPeak(samples: MemMessage[]): Peak | null {
  if (!samples.length) return null;
  let bytes = 0, top = 0, grew = 0;
  for (let i = 0; i < samples.length; i++) {
    bytes = Math.max(bytes, samples[i].peak);
    if (highest(samples[i]) > highest(samples[top])) top = i;
    if (samples[i].peak > samples[grew].peak) grew = i;
  }
  if (highest(samples[top]) >= bytes) return { bytes, ts: samples[top].ts, known: true };
  // Without `high`, it was just before the sample in which it grew for the last time.
  return { bytes, ts: samples[grew].ts, known: grew > 0 };
}
