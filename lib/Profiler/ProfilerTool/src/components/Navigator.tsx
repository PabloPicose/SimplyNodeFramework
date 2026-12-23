import React, { useMemo, useRef } from 'react';
import type { MarkMessage } from '../hooks/useProfilerSocket';
import type { Recording } from '../recording';
import { samplesIn } from '../recording';
import { markColor } from '../markUtils';
import { fmtNs } from '../spanUtils';
import { Button } from './Section';

export interface TimeWindow {
  from: number;
  to: number;
}

interface Props {
  recording: Recording;
  marks: MarkMessage[];
  window: TimeWindow;
  onWindow: (w: TimeWindow) => void;
}

const W = 1000, H = 90, GRAPH_H = 64;
const WIDTHS = [1e7, 1e8, 1e9, 1e10, 6e10, 6e11, 3.6e12];

// The whole recording: memory over time, the events under it, and the part shown
// below. Click or drag to move it.
export const Navigator: React.FC<Props> = ({ recording, marks, window: view, onWindow }) => {
  const svg = useRef<SVGSVGElement>(null);
  const end = Math.max(recording.endNs, 1);
  const width = view.to - view.from;
  const x = (ts: number) => (ts / end) * W;

  const line = useMemo(() => {
    const samples = samplesIn(recording.mem, 0, end, W, s => s.bytes);
    const max = samples.reduce((m, s) => Math.max(m, s.bytes), 1);
    return samples.map(s => `${((s.ts / end) * W).toFixed(1)},${(GRAPH_H - 4 - (s.bytes / max) * (GRAPH_H - 8)).toFixed(1)}`).join(' ');
  }, [recording, end]);

  // One dot per pixel is enough.
  const dots = useMemo(() => {
    const byPixel = new Map<string, MarkMessage>();
    for (const m of marks) byPixel.set(`${Math.round((m.ts / end) * W)}:${markColor(m)}`, m);
    return [...byPixel.values()];
  }, [marks, end]);

  const place = (center: number, newWidth: number) => {
    const w = Math.min(newWidth, end);
    const from = Math.min(Math.max(center - w / 2, 0), end - w);
    onWindow({ from, to: from + w });
  };
  const center = (view.from + view.to) / 2;
  const pointer = (e: React.PointerEvent) => {
    const box = svg.current!.getBoundingClientRect();
    place(((e.clientX - box.left) / box.width) * end, width);
  };
  const wall = (ts: number) => new Date(recording.startWall + ts / 1e6).toLocaleString();

  return (
    <div>
      <svg
        ref={svg} viewBox={`0 0 ${W} ${H}`} preserveAspectRatio="none" aria-label="Whole recording"
        style={{ width: '100%', height: H, display: 'block', cursor: 'crosshair', touchAction: 'none' }}
        onPointerDown={e => { e.currentTarget.setPointerCapture(e.pointerId); pointer(e); }}
        onPointerMove={e => { if (e.buttons & 1) pointer(e); }}
      >
        <polyline points={line} fill="none" stroke="#34d399" strokeWidth={1} vectorEffect="non-scaling-stroke" />
        {dots.map(m => (
          <line key={m.seq} x1={x(m.ts)} x2={x(m.ts)} y1={GRAPH_H + 4} y2={H - 6}
            stroke={markColor(m)} strokeWidth={2} vectorEffect="non-scaling-stroke" />
        ))}
        <rect x={x(view.from)} y={0} width={Math.max(2, x(width))} height={H}
          fill="#38bdf8" fillOpacity={0.2} stroke="#38bdf8" vectorEffect="non-scaling-stroke" />
      </svg>
      <div style={{ display: 'flex', justifyContent: 'space-between', fontSize: 11, color: '#64748b' }}>
        <span>{wall(0)}</span>
        <span style={{ color: '#e2e8f0' }}>{wall(view.from)} · {fmtNs(Math.round(width))}</span>
        <span>{wall(end)}</span>
      </div>
      <div style={{ display: 'flex', gap: 6, marginTop: 6, flexWrap: 'wrap', justifyContent: 'center' }}>
        <Button onClick={() => place(center - width / 2, width)} aria-label="Earlier">◀</Button>
        {WIDTHS.filter(w => w < end).map(w => (
          <Button key={w} active={Math.abs(width - w) < 1} onClick={() => place(center, w)}>
            {w >= 3.6e12 ? '1 h' : w >= 6e10 ? `${w / 6e10} min` : w >= 1e9 ? `${w / 1e9} s` : `${w / 1e6} ms`}
          </Button>
        ))}
        <Button active={width >= end} onClick={() => place(center, end)}>All</Button>
        <Button onClick={() => place(center + width / 2, width)} aria-label="Later">▶</Button>
      </div>
    </div>
  );
};
