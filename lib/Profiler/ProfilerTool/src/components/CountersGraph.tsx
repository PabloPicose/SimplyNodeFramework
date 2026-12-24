import React, { useSyncExternalStore } from 'react';
import type { CounterPoint, Counters } from '../counters.ts';
import { fmtCount, indexAt, pointsIn, stepPath } from '../counters.ts';
import { useTimeGestures, useWidth } from '../hooks/useTimeControl';
import type { TimeCursor } from '../hooks/useTimeCursor';
import type { TimeControl } from '../timeView';
import { rulerTicks, shortTime } from '../timeView';
import { CursorLines } from './CursorLines';

interface Props {
  counters: Counters;
  time: TimeControl;   // that of the memory graph, which is just above
  cursor: TimeCursor;
}

const LABEL_W = 80, ROW_H = 84, TOP = 24, BOTTOM = 10, RULER_H = 20;
const PLOT_H = ROW_H - TOP - BOTTOM;
const COLORS = ['#38bdf8', '#fb923c', '#a3e635', '#e879f9', '#2dd4bf', '#fbbf24'];

// The value under the mouse, or at the end if it is somewhere else.
const Value: React.FC<{ points: CounterPoint[]; cursor: TimeCursor; end: number }> = ({ points, cursor, end }) => {
  const hover = useSyncExternalStore(cursor.store.subscribe, cursor.store.get);
  const view = hover && cursor.views[hover.graph];
  const ts = hover && view ? view.from + hover.part * (view.to - view.from) : end;
  const at = points[indexAt(points, ts)];
  return <>{at && !Number.isNaN(at.v) ? fmtCount(at.v) : '-'}</>;
};

export const CountersGraph: React.FC<Props> = ({ counters, time, cursor }) => {
  const [widthRef, width] = useWidth();
  const plotW = Math.max(width - LABEL_W, 1);
  const { view } = time;
  const viewWidth = view.to - view.from;
  const { ref, onPointerDown, onPointerMove, onPointerLeave, onPointerUp, onPointerCancel } = useTimeGestures(time, LABEL_W, plotW,
    ts => cursor.setPin(ts, 'memory'),
    part => cursor.store.set(part === null ? null : { graph: 'memory', part }));
  const names = Object.keys(counters).sort((a, b) => a.localeCompare(b));
  const xOf = (ts: number) => LABEL_W + ((ts - view.from) / viewWidth) * plotW;
  const height = names.length * ROW_H + RULER_H;

  return (
    <div ref={widthRef} style={{ userSelect: 'none', fontFamily: 'monospace' }}>
      <div {...{ ref, onPointerDown, onPointerMove, onPointerLeave, onPointerUp, onPointerCancel }} style={{ position: 'relative', cursor: 'grab', touchAction: 'pan-y' }}>
        <svg width={width} height={height} style={{ display: 'block' }} aria-label="Counters">
          <defs>
            <clipPath id="snf-counters-clip"><rect x={LABEL_W} y={0} width={plotW} height={height} /></clipPath>
          </defs>
          {names.map((name, i) => {
            const shown = pointsIn(counters[name], view.from, view.to, 800);
            // Each one has its own scale, always with 0. What was before the view only counts for its last value.
            let low = 0, high = 0;
            for (const p of shown) {
              if (Number.isNaN(p.v)) continue;
              low = Math.min(low, p.ts < view.from ? p.v : p.lo);
              high = Math.max(high, p.ts < view.from ? p.v : p.hi);
            }
            if (low === high) high = 1;
            const top = i * ROW_H;
            const yOf = (v: number) => top + TOP + PLOT_H - ((v - low) / (high - low)) * PLOT_H;
            return (
              <g key={name}>
                {[...new Set([low, 0, high])].map(v => (
                  <g key={v}>
                    <line x1={LABEL_W} x2={width} y1={yOf(v)} y2={yOf(v)} stroke="#1e293b" />
                    <text x={LABEL_W - 6} y={yOf(v) + 4} textAnchor="end" fill="#94a3b8" fontSize={11}>{fmtCount(v)}</text>
                  </g>
                ))}
                <path d={stepPath(shown, Math.min(view.to, time.limits.to), xOf, yOf)} clipPath="url(#snf-counters-clip)"
                  fill="none" stroke={COLORS[i % COLORS.length]} strokeWidth={1.5} />
                <text x={LABEL_W + 4} y={top + 15} fill="#e2e8f0" fontSize={12}>
                  {name}: <tspan fill={COLORS[i % COLORS.length]} fontWeight="bold"><Value points={counters[name]} cursor={cursor} end={view.to} /></tspan>
                </text>
              </g>
            );
          })}
          {rulerTicks(viewWidth, plotW).map(t => (
            <text key={t} x={xOf(view.from + t) + 4} y={height - 5} fill="#94a3b8" fontSize={11}>{t === 0 ? '0' : shortTime(t)}</text>
          ))}
        </svg>
        <CursorLines cursor={cursor} graph="memory" left={LABEL_W} width={plotW} label={time.label} />
      </div>
    </div>
  );
};
