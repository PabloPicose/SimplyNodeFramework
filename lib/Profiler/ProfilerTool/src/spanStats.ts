import type { SpanMessage } from './hooks/useProfilerSocket';
import { SpanMatcher } from './spanMatcher.ts';
import type { MatchedSpan } from './spanMatcher.ts';

export interface SpanStat {
  cat: string;
  name: string;
  calls: number;
  totalNs: number;
  selfNs: number;
  cpuNs: number;   // NaN if unknown
  avgNs: number;
  p99Ns: number;
  maxNs: number;
}

interface Entry {
  cat: string;
  name: string;
  calls: number;
  totalNs: number;
  selfNs: number;
  cpuNs: number;
  maxNs: number;
  buckets: Map<number, number>;
}

// Durations are counted in buckets 2% wide, so that the percentile covers every
// call since the start without keeping them all.
const LOG_BASE = Math.log(1.02);

// Statistics of every span received, not only of those still on the timeline.
export class SpanStats {
  private matcher = new SpanMatcher();
  private entries = new Map<string, Entry>();

  feed(events: SpanMessage[]) {
    for (const event of events) {
      const span = this.matcher.feed(event);
      if (span) this.add(span);
    }
  }

  add(span: MatchedSpan) {
    const { cat, name } = span.begin;
    const key = `${cat}\0${name}`;
    let e = this.entries.get(key);
    if (!e) {
      e = { cat, name, calls: 0, totalNs: 0, selfNs: 0, cpuNs: 0, maxNs: 0, buckets: new Map() };
      this.entries.set(key, e);
    }
    e.calls++;
    e.totalNs += span.durationNs;
    e.selfNs += span.selfNs;
    e.cpuNs += span.cpuNs ?? NaN;
    e.maxNs = Math.max(e.maxNs, span.durationNs);
    const bucket = Math.ceil(Math.log(Math.max(span.durationNs, 1)) / LOG_BASE);
    e.buckets.set(bucket, (e.buckets.get(bucket) ?? 0) + 1);
  }

  // Forgets the totals, not the spans that are open right now.
  reset() {
    this.entries.clear();
  }

  snapshot(): SpanStat[] {
    return [...this.entries.values()].map(e => ({
      cat: e.cat,
      name: e.name,
      calls: e.calls,
      totalNs: e.totalNs,
      selfNs: e.selfNs,
      cpuNs: e.cpuNs,
      avgNs: e.totalNs / e.calls,
      p99Ns: percentile(e, 0.99),
      maxNs: e.maxNs,
    }));
  }
}

function percentile(e: Entry, p: number): number {
  const target = Math.ceil(e.calls * p);
  let seen = 0;
  for (const bucket of [...e.buckets.keys()].sort((a, b) => a - b)) {
    seen += e.buckets.get(bucket)!;
    if (seen >= target) return Math.min(Math.exp(bucket * LOG_BASE), e.maxNs);
  }
  return e.maxNs;
}
