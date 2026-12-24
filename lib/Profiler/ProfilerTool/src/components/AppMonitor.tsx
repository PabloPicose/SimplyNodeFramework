import React from 'react';
import type { SysMessage } from '../hooks/useProfilerSocket';

const W = 420, H = 110, PL = 56, PT = 8, PB = 10, PR = 8;

interface ChartProps {
  title: string;
  tip: string;
  color: string;
  points: { ts: number; v: number }[];
  atLeast: number;     // the top of the scale is never under this
  text: (v: number) => string;
  when: string;
}

const Chart: React.FC<ChartProps> = ({ title, tip, color, points, atLeast, text, when }) => {
  const from = points[0].ts, range = points[points.length - 1].ts - from || 1;
  const top = Math.max(atLeast, ...points.map(p => p.v)) * 1.1;
  const y = (v: number) => PT + (H - PT - PB) * (1 - v / top);
  const last = when ? points.reduce((sum, p) => sum + p.v, 0) / points.length : points[points.length - 1].v;
  return (
    <div data-tip={tip}>
      <strong>{title}</strong> <span style={{ color }}>{text(last)}</span>{when}
      <svg width={W} height={H} style={{ display: 'block' }} aria-label={title}>
        {[0, top / 2, top].map(v => (
          <g key={v}>
            <line x1={PL} x2={W - PR} y1={y(v)} y2={y(v)} stroke="#1e293b" />
            <text x={PL - 4} y={y(v) + 4} textAnchor="end" fill="#94a3b8" fontSize={10}>{v === 0 ? '0' : text(v)}</text>
          </g>
        ))}
        <polyline fill="none" stroke={color} strokeWidth={1.5}
          points={points.map(p => `${(PL + ((p.ts - from) / range) * (W - PL - PR)).toFixed(1)},${y(p.v).toFixed(1)}`).join(' ')} />
      </svg>
    </div>
  );
};

const percent = (v: number) => `${(v * 100).toFixed(v < 0.1 ? 1 : 0)}%`;
const megabytes = (v: number) => v >= 1e9 ? `${(v / 1e9).toFixed(2)} GB` : `${(v / 1e6).toFixed(1)} MB`;

// CPU and RAM of the application alone. Older recordings do not have them.
export const AppMonitor: React.FC<{ samples: SysMessage[]; average?: boolean }> = ({ samples, average = false }) => {
  const known = samples.filter(s => s.proc);
  if (!known.length) return <div style={{ padding: 16, color: '#888' }}>No data of the application yet…</div>;
  const when = average ? ' on average in this part' : '';
  return (
    <div style={{ color: '#ccc', fontFamily: 'monospace', fontSize: 12, display: 'flex', flexWrap: 'wrap', gap: 24, justifyContent: 'space-around' }}>
      <Chart title="CPU" color="#60a5fa" atLeast={0.1} text={percent} when={when}
        tip="CPU that all the threads of the application use together, without the profiler. 100% is one whole core, so with several busy threads it goes over 100%"
        points={known.map(s => ({ ts: s.ts, v: s.proc!.cpu }))} />
      <Chart title="RAM" color="#a78bfa" atLeast={1e6} text={megabytes} when={when}
        tip="RAM the application takes from the computer: its data, its code and its libraries, and the profiler too. It also counts what is taken with malloc(), such as that of SQLite or MySQL, which Memory does not show"
        points={known.map(s => ({ ts: s.ts, v: s.proc!.ram }))} />
    </div>
  );
};
