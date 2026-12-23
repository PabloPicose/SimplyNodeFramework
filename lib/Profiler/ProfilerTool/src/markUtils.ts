import type { MarkMessage } from './hooks/useProfilerSocket';

const LEVEL_COLORS: Record<string, string> = {
  DEBUG: '#64748b',
  INFO: '#60a5fa',
  WARNING: '#fbbf24',
  ERROR: '#f87171',
  CRITICAL: '#f43f5e',
};

// One for each category of TRACE_MARK, in the order in which they appear. None is
// like those of the logs. With more categories, they repeat.
const CATEGORY_COLORS = ['#e879f9', '#a3e635', '#a78bfa', '#fb923c', '#2dd4bf'];
const categories = new Map<string, string>();

function categoryColor(category: string): string {
  let color = categories.get(category);
  if (!color) {
    color = CATEGORY_COLORS[categories.size % CATEGORY_COLORS.length];
    categories.set(category, color);
  }
  return color;
}

export function markColor(m: MarkMessage): string {
  return m.kind === 'mark' ? categoryColor(m.cat) : LEVEL_COLORS[m.level ?? ''] ?? '#60a5fa';
}

export function markTitle(m: MarkMessage): string {
  return `${wallTime(m)}  ${m.kind === 'mark' ? m.cat : `${m.level}  ${m.cat}`}\n${m.text}`;
}

// Local time with milliseconds, and the day if it is not today.
export function wallTime(m: MarkMessage): string {
  const d = new Date(m.wall);
  const pad = (n: number, width = 2) => String(n).padStart(width, '0');
  const day = d.toDateString() === new Date().toDateString() ? '' : `${pad(d.getMonth() + 1)}-${pad(d.getDate())} `;
  return `${day}${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}.${pad(d.getMilliseconds(), 3)}`;
}

// Which events to show: all, those of one kind, or only those with a category (marks)
// or a level (logs).
export interface MarkGroup {
  kind?: MarkMessage['kind'];
  name?: string;
}

export const groupName = (m: MarkMessage) => m.kind === 'mark' ? m.cat : m.level ?? '';

export function filterMarks(marks: MarkMessage[], filter: string, group: MarkGroup): MarkMessage[] {
  const needle = filter.trim().toLowerCase();
  return marks.filter(m =>
    (!group.kind || m.kind === group.kind) &&
    (group.name === undefined || groupName(m) === group.name) &&
    (!needle || m.text.toLowerCase().includes(needle) || m.cat.toLowerCase().includes(needle)));
}

// The names there are of each kind, sorted, and how many events each has.
export function markGroups(marks: MarkMessage[]): Record<MarkMessage['kind'], [string, number][]> {
  const counts = { mark: new Map<string, number>(), log: new Map<string, number>() };
  for (const m of marks) counts[m.kind].set(groupName(m), (counts[m.kind].get(groupName(m)) ?? 0) + 1);
  const sorted = (c: Map<string, number>) => [...c].sort(([a], [b]) => a.localeCompare(b));
  return { mark: sorted(counts.mark), log: sorted(counts.log) };
}
