import type { MarkMessage } from './hooks/useProfilerSocket';

const LEVEL_COLORS: Record<string, string> = {
  DEBUG: '#64748b',
  INFO: '#60a5fa',
  WARNING: '#fbbf24',
  ERROR: '#f87171',
  CRITICAL: '#f43f5e',
};

export function markColor(m: MarkMessage): string {
  return m.kind === 'mark' ? '#e879f9' : LEVEL_COLORS[m.level ?? ''] ?? '#60a5fa';
}

export function markTitle(m: MarkMessage): string {
  return `${wallTime(m)}  ${m.level ?? 'MARK'}  ${m.cat}\n${m.text}`;
}

// Local time with milliseconds.
export function wallTime(m: MarkMessage): string {
  const d = new Date(m.wall);
  const pad = (n: number, width = 2) => String(n).padStart(width, '0');
  return `${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}.${pad(d.getMilliseconds(), 3)}`;
}
