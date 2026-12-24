import type { SpanMessage } from './hooks/useProfilerSocket';

export interface MatchedSpan {
  begin: SpanMessage;
  end: SpanMessage;
  durationNs: number;
  selfNs: number;   // without the time of the spans inside it
  queuedNs?: number;  // tasks: how long it waited for a thread before it began
  cpuNs?: number;   // the part of durationNs in which the thread was using the CPU
}

interface OpenSpan {
  begin: SpanMessage;
  queuedNs?: number;
  childNs: number;
}

// Pairs the BEGIN and END events of each thread. Both carry their depth, so when
// one is missing (full buffer, or older than what we keep) only that span is
// lost: the ones around it still pair correctly.
export class SpanMatcher {
  private open = new Map<number, OpenSpan[]>();

  // Returns the span that `m` closes, if any.
  feed(m: SpanMessage): MatchedSpan | null {
    if (m.ph === 'I') return null;
    let stack = this.open.get(m.tid);
    if (!stack) this.open.set(m.tid, stack = []);
    const depth = m.d ?? 0;

    if (m.ph === 'Q') {
      const task = stack[stack.length - 1];
      if (task && (task.begin.d ?? 0) === depth) task.queuedNs = m.ns;
      return null;
    }

    if (m.ph === 'B') {
      // Whatever is still open at this depth or deeper lost its END.
      while (stack.length && (stack[stack.length - 1].begin.d ?? 0) >= depth) stack.pop();
      stack.push({ begin: m, childNs: 0 });
      return null;
    }

    while (stack.length && (stack[stack.length - 1].begin.d ?? 0) > depth) stack.pop();
    const top = stack[stack.length - 1];
    if (!top || (top.begin.d ?? 0) !== depth) return null;  // its BEGIN was lost
    stack.pop();

    const durationNs = m.ts - top.begin.ts;
    if (stack.length) stack[stack.length - 1].childNs += durationNs;
    const cpuNs = m.cpu === undefined || top.begin.cpu === undefined ? undefined
      : Math.max(0, Math.min(durationNs, m.cpu - top.begin.cpu));
    return { begin: top.begin, end: m, durationNs, selfNs: Math.max(0, durationNs - top.childNs), cpuNs, queuedNs: top.queuedNs };
  }
}
