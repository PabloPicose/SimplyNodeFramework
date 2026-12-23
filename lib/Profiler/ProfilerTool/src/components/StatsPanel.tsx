import React, { useMemo, useState } from 'react';
import type { SpanStat } from '../spanStats';
import { fmtNs, spanColor } from '../spanUtils';

interface Props {
  stats: SpanStat[];
  onReset?: () => void;   // live only
}

type Column = 'name' | 'cat' | 'calls' | 'totalNs' | 'selfNs' | 'avgNs' | 'p99Ns' | 'maxNs';

const COLUMNS: { key: Column; label: string; title: string }[] = [
  { key: 'name',    label: 'span',     title: 'Name of the span' },
  { key: 'cat',     label: 'category', title: 'Category' },
  { key: 'calls',   label: 'calls',    title: 'Times it ran' },
  { key: 'totalNs', label: 'total',    title: 'Time inside the span, over all threads. Recursive calls count again: see self' },
  { key: 'selfNs',  label: 'self',     title: 'Total without the spans inside it' },
  { key: 'avgNs',   label: 'avg',      title: 'Average duration' },
  { key: 'p99Ns',   label: 'p99',      title: '99% of the calls took this or less (within 2%)' },
  { key: 'maxNs',   label: 'max',      title: 'Longest call' },
];
const MAX_ROWS = 200;

export const StatsPanel: React.FC<Props> = ({ stats, onReset }) => {
  const [sortBy, setSortBy] = useState<Column>('selfNs');
  const [descending, setDescending] = useState(true);

  const rows = useMemo(() => {
    const sign = descending ? -1 : 1;
    return [...stats].sort((a, b) => {
      const x = a[sortBy], y = b[sortBy];
      return sign * (typeof x === 'string' ? x.localeCompare(y as string) : x - (y as number));
    }).slice(0, MAX_ROWS);
  }, [stats, sortBy, descending]);

  const sort = (key: Column) => {
    if (key === sortBy) setDescending(d => !d);
    else { setSortBy(key); setDescending(key !== 'name' && key !== 'cat'); }
  };

  return (
    <div style={{ fontFamily: 'monospace', fontSize: 12, textAlign: 'left' }}>
      <div style={{ display: 'flex', gap: 12, alignItems: 'center', marginBottom: 6, color: '#94a3b8' }}>
        <span>{stats.length} spans {onReset ? 'since the dashboard connected' : 'in the whole recording'}</span>
        {onReset && <button onClick={onReset} style={{
          background: '#1e293b', color: '#e2e8f0', border: '1px solid #334155',
          borderRadius: 4, padding: '2px 10px', font: 'inherit', cursor: 'pointer',
        }}>Reset</button>}
      </div>
      <div style={{ maxHeight: 240, overflow: 'auto' }}>
        <table style={{ width: '100%', borderCollapse: 'collapse' }}>
          <thead>
            <tr>
              {COLUMNS.map(c => (
                <th key={c.key} title={c.title} onClick={() => sort(c.key)}
                  aria-sort={c.key !== sortBy ? 'none' : descending ? 'descending' : 'ascending'}
                  style={{
                    position: 'sticky', top: 0, background: '#0f172a', cursor: 'pointer', padding: '3px 8px',
                    color: c.key === sortBy ? '#38bdf8' : '#64748b', fontWeight: 400, whiteSpace: 'nowrap',
                    textAlign: c.key === 'name' || c.key === 'cat' ? 'left' : 'right',
                  }}>
                  {c.label}{c.key === sortBy ? (descending ? ' ↓' : ' ↑') : ''}
                </th>
              ))}
            </tr>
          </thead>
          <tbody>
            {rows.map(s => (
              <tr key={`${s.cat}\0${s.name}`} style={{ borderTop: '1px solid #1e293b' }}>
                <td style={{ padding: '3px 8px', color: '#e2e8f0', wordBreak: 'break-all' }}>
                  <span style={{
                    display: 'inline-block', width: 7, height: 7, borderRadius: '50%',
                    background: spanColor(s.cat, s.name), marginRight: 7,
                  }} />
                  {s.name}
                </td>
                <td style={{ padding: '3px 8px', color: '#94a3b8' }}>{s.cat}</td>
                {[s.calls.toLocaleString(), ...[s.totalNs, s.selfNs, s.avgNs, s.p99Ns, s.maxNs].map(v => fmtNs(Math.round(v)))]
                  .map((text, i) => (
                    <td key={i} style={{ padding: '3px 8px', color: '#cbd5e1', textAlign: 'right', whiteSpace: 'nowrap' }}>
                      {text}
                    </td>
                  ))}
              </tr>
            ))}
          </tbody>
        </table>
      </div>
    </div>
  );
};
