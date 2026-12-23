import { createContext, useCallback, useContext } from 'react';
import type { SysMessage } from './hooks/useProfilerSocket';

// Names given by the application, by thread id.
export const ThreadNames = createContext<Record<string, string>>({});

export function useThreadLabel(): (tid: number) => string {
  const names = useContext(ThreadNames);
  return useCallback(tid => names[tid] ?? `T${tid.toString(16).slice(-4).toUpperCase()}`, [names]);
}

// The CPU used by each thread in [from, to], on average. 1 is a whole core.
export function threadCpu(samples: SysMessage[], from: number, to: number): Map<number, number> {
  const sums = new Map<number, { sum: number; count: number }>();
  for (let i = 0; i < samples.length; i++) {
    // Each sample is about the time since the previous one.
    const start = i > 0 ? samples[i - 1].ts : samples[i].ts - 5e8;
    if (samples[i].ts < from || start > to) continue;
    for (const [tid, cpu] of Object.entries(samples[i].threads ?? {})) {
      const s = sums.get(Number(tid)) ?? { sum: 0, count: 0 };
      s.sum += cpu;
      s.count++;
      sums.set(Number(tid), s);
    }
  }
  return new Map([...sums].map(([tid, { sum, count }]) => [tid, sum / count]));
}

export function fmtCpu(cpu: number): string {
  const percent = cpu * 100;
  return percent > 0 && percent < 0.1 ? '<0.1%' : `${percent.toFixed(percent < 10 ? 1 : 0)}%`;
}
