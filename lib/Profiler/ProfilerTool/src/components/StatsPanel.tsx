import React, { useMemo, useState } from 'react';
import type { SpanStat } from '../spanStats';
import { describeSpan, fmtNs, spanColor, workAndWait } from '../spanUtils';

interface Props {
  stats: SpanStat[];
  onReset?: () => void;   // live only
  onPick: (name: { cat: string; name: string }) => void;
}

type Column = 'name' | 'cat' | 'calls' | 'totalNs' | 'selfNs' | 'cpuNs' | 'avgNs' | 'p99Ns' | 'maxNs';

const COLUMNS: { key: Column; label: string; help: string }[] = [
  { key: 'name',    label: 'name',     help: 'The name given in TRACE_EVENT("category", "name")' },
  { key: 'cat',     label: 'category', help: 'The category given in TRACE_EVENT("category", "name")' },
  { key: 'calls',   label: 'calls',    help: 'How many times it ran' },
  { key: 'totalNs', label: 'total',    help: 'Time of all the calls together, including what they call. Example: "make pizza" includes the time of "bake".\n\nWith several threads, or with functions that call themselves, it can be more than the time elapsed.' },
  { key: 'selfNs',  label: 'self',     help: 'Like total, but without the time of the measured code it calls: what it takes by itself.\n\nThe best column to find what to optimise.' },
  { key: 'cpuNs',   label: 'working',  help: 'Of total, the time using the CPU. The rest it was waiting: asleep, or for the network, the disk, a mutex, another thread or a free core.\n\nMuch total and little working: optimising that code does not help, look at what it waits for.' },
  { key: 'avgNs',   label: 'avg',      help: 'What one call takes on average (total / calls)' },
  { key: 'p99Ns',   label: 'p99',      help: '99 of every 100 calls took this or less: the usual worst case, leaving out rare exceptions' },
  { key: 'maxNs',   label: 'max',      help: 'What the slowest call took' },
];

// The numbers of a row, in words.
function explain(s: SpanStat, key: Column): string {
  const time = (ns: number) => fmtNs(Math.round(ns));
  switch (key) {
    case 'name':
    case 'cat':     return `${describeSpan(s.cat, s.name)}\n\nClick to go to its slowest call in the timeline`;
    case 'calls':   return `"${s.name}" ran ${s.calls.toLocaleString()} times`;
    case 'totalNs': return `The ${s.calls.toLocaleString()} calls to "${s.name}" took ${time(s.totalNs)} together, including what they call`;
    case 'selfNs':
      return s.selfNs >= s.totalNs
        ? `"${s.name}" does not call any other measured code: self is the same as total`
        : `Of the ${time(s.totalNs)} of "${s.name}", ${time(s.selfNs)} (${(100 * s.selfNs / s.totalNs).toFixed(0)}%) are its own; the rest is measured code that it calls`;
    case 'cpuNs': {
      if (Number.isNaN(s.cpuNs)) return 'This recording does not have it';
      const { working, waiting } = workAndWait(s.cpuNs, s.totalNs);
      return `Of the ${time(s.totalNs)} of "${s.name}", it was working ${working} and waiting ${waiting}`;
    }
    case 'avgNs':   return `One call to "${s.name}" takes ${time(s.avgNs)} on average`;
    case 'p99Ns':   return `99 of every 100 calls to "${s.name}" took ${time(s.p99Ns)} or less`;
    case 'maxNs':   return `The slowest call to "${s.name}" took ${time(s.maxNs)}. Click to go to the slowest`;
  }
}

const MAX_ROWS = 200;

export const StatsPanel: React.FC<Props> = ({ stats, onReset, onPick }) => {
  const [sortBy, setSortBy] = useState<Column>('selfNs');
  const [descending, setDescending] = useState(true);

  const rows = useMemo(() => {
    const sign = descending ? -1 : 1;
    return [...stats].sort((a, b) => {
      const x = a[sortBy], y = b[sortBy];
      if (Number.isNaN(x) || Number.isNaN(y)) return Number(Number.isNaN(x)) - Number(Number.isNaN(y));  // unknown, last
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
        <span>{onReset ? 'All the bars this page has received since it was opened or reset' : 'The whole recording'}</span>
        {onReset && <button onClick={onReset} data-tip="Start counting again from now" style={{
          background: '#1e293b', color: '#e2e8f0', border: '1px solid #334155',
          borderRadius: 4, padding: '2px 10px', font: 'inherit', cursor: 'pointer',
        }}>Reset</button>}
      </div>
      <div style={{ maxHeight: 240, overflow: 'auto' }}>
        <table style={{ width: '100%', borderCollapse: 'collapse' }}>
          <thead>
            <tr>
              {COLUMNS.map(c => (
                <th key={c.key} data-tip={c.help} onClick={() => sort(c.key)}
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
              <tr key={`${s.cat}\0${s.name}`} onClick={() => onPick(s)} style={{ borderTop: '1px solid #1e293b', cursor: 'pointer' }}>
                <td data-tip={explain(s, 'name')} style={{ padding: '3px 8px', color: '#e2e8f0', wordBreak: 'break-all' }}>
                  <span style={{
                    display: 'inline-block', width: 7, height: 7, borderRadius: '50%',
                    background: spanColor(s.cat, s.name), marginRight: 7,
                  }} />
                  {s.name}
                </td>
                <td data-tip={explain(s, 'cat')} style={{ padding: '3px 8px', color: '#94a3b8' }}>{s.cat}</td>
                {[s.calls.toLocaleString(), ...[s.totalNs, s.selfNs, s.cpuNs, s.avgNs, s.p99Ns, s.maxNs].map(v => Number.isNaN(v) ? '-' : fmtNs(Math.round(v)))]
                  .map((text, i) => (
                    <td key={i} data-tip={explain(s, COLUMNS[i + 2].key)} style={{ padding: '3px 8px', color: '#cbd5e1', textAlign: 'right', whiteSpace: 'nowrap' }}>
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
