import React, { useMemo, useState } from 'react';
import type { CompleteSpan } from '../spanUtils';
import { fmtNs, rowsOf, spanColor, spanKey, workAndWait } from '../spanUtils';
import type { MarkMessage, SysMessage } from '../hooks/useProfilerSocket';
import { useTimeGestures, useWidth } from '../hooks/useTimeControl';
import { markColor, markTitle } from '../markUtils';
import { fmtCpu, threadCpu, useThreadLabel } from '../threads';
import type { TimeCursor } from '../hooks/useTimeCursor';
import type { TimeControl } from '../timeView';
import { rulerTicks, shortTime } from '../timeView';
import { CursorLines } from './CursorLines';
import { TimeScrollbar } from './TimeControls';

interface Props {
  spans: CompleteSpan[];   // there can be more than those of the window
  automatic: boolean;  // show also the bars that SNF adds by itself
  about: Record<string, string[]>;  // what each thread is for
  sys: SysMessage[];
  time: TimeControl;
  cursor: TimeCursor;
  selectedSpan: CompleteSpan | null;
  onSelectSpan: (s: CompleteSpan | null) => void;
  marks: MarkMessage[];
  selectedMark: MarkMessage | null;
  onSelectMark: (m: MarkMessage | null) => void;
}

interface TooltipState {
  span: CompleteSpan;
  clientX: number;
  clientY: number;
}

const ROW_H      = 24;
const LABEL_W    = 120;
const MIN_W      = 2;
const PAD        = 7;     // above and below the bars of a thread
const RULER_H    = 26;
const MAX_HEIGHT = 'max(480px, 80vh)';   // with more threads, it scrolls

// What fits in LABEL_W.
function shortLabel(label: string): string {
  return label.length > 15 ? label.slice(0, 14) + '…' : label;
}

// Puts one thread under another.
function stack<T extends { rows: number }>(sorted: T[]) {
  const threads: (T & { y: number; height: number })[] = [];
  let y = 0;
  for (const t of sorted) {
    const height = t.rows * ROW_H + 2 * PAD;
    threads.push({ ...t, y, height });
    y += height;
  }
  return { threads, height: y };
}

export const TraceTimeline: React.FC<Props> = ({
  spans, automatic, about, sys, time, cursor, selectedSpan, onSelectSpan, marks, selectedMark, onSelectMark,
}) => {
  const threadLabel = useThreadLabel();
  const [tooltip, setTooltip] = useState<TooltipState | null>(null);
  const [widthRef, width] = useWidth();
  const plotW = Math.max(width - LABEL_W, 1);
  const { view } = time;
  const viewWidth = view.to - view.from;
  const xOf = (ts: number) => LABEL_W + ((ts - view.from) / viewWidth) * plotW;
  const { clickable, ...gestures } = useTimeGestures(time, LABEL_W, plotW,
    ts => { onSelectSpan(null); cursor.setPin(ts, 'timeline'); },
    part => cursor.store.set(part === null ? null : { graph: 'timeline', part }));

  const rows = useMemo(() => rowsOf(spans, automatic), [spans, automatic]);
  // The main thread first, then those named by the application, then the pools of SNF.
  const { threads, height } = useMemo(() => {
    const depths = new Map<number, number>();
    for (const [s, row] of rows) depths.set(s.tid, Math.max(depths.get(s.tid) ?? 0, row));
    for (const m of marks) if (!depths.has(m.tid)) depths.set(m.tid, 0);  // a place for its dots
    const rank = (label: string) => label === 'main' ? 0 : /^(pool|task|sql)-\d+$/.test(label) ? 2 : 1;
    const sorted = [...depths].map(([tid, depth]) => ({ tid, label: threadLabel(tid), rows: depth + 1 }))
      .sort((a, b) => rank(a.label) - rank(b.label) ||
        a.label.localeCompare(b.label, 'en', { numeric: true }) || a.tid - b.tid);
    return stack(sorted);
  }, [rows, marks, threadLabel]);

  const cpu = useMemo(() => threadCpu(sys, view.from, view.to), [sys, view.from, view.to]);
  const threadTip = (tid: number, label: string) => {
    const used = cpu.get(tid);
    return [
      label,
      ...(about[tid] ?? ['Say here what it is for with SNF_PROFILER_THREAD_INFO']).map(line => `• ${line}`),
      ...(used === undefined ? [] : ['', `CPU: ${fmtCpu(used)} of one core, on average in the time shown`]),
    ].join('\n');
  };

  // The bars to draw. Those too thin to tell from the previous one are left out.
  const bars = useMemo(() => {
    const top = new Map(threads.map(t => [t.tid, t.y + PAD]));
    const lastX = new Map<number, number>();
    const visible = [...rows.keys()].filter(s => s.endNs >= view.from && s.beginNs <= view.to).sort((a, b) => a.beginNs - b.beginNs);
    const result: { span: CompleteSpan; x: number; y: number; w: number }[] = [];
    for (const span of visible) {
      const x = LABEL_W + Math.max(0, (span.beginNs - view.from) / viewWidth) * plotW;
      const end = LABEL_W + Math.min(1, (span.endNs - view.from) / viewWidth) * plotW;
      const w = Math.max(MIN_W, end - x);
      const y = (top.get(span.tid) ?? 0) + rows.get(span)! * ROW_H;
      if (x + w < (lastX.get(y) ?? -1) + 1) continue;
      lastX.set(y, x + w);
      result.push({ span, x, y, w });
    }
    return result;
  }, [rows, threads, view.from, view.to, viewWidth, plotW]);

  // Marks and memory go further back than the bars.
  const missing = spans.length > 0 && spans.every(s => s.beginNs > view.to)
    ? 'The bars of this moment are not here: the application remembers the last 20 000. SNF_PROFILER_RECORD keeps them all'
    : 'Nothing measured here';
  const ticks = rulerTicks(viewWidth, plotW);
  const selectedKey = selectedSpan ? spanKey(selectedSpan) : null;
  const visibleMarks = marks.filter(m => m.ts >= view.from && m.ts <= view.to);
  const rowTop = new Map(threads.map(t => [t.tid, t.y]));
  const markTip = (m: MarkMessage) => `${markTitle(m)}\nin ${threadLabel(m.tid)}`;
  const contentH = Math.max(height, 3 * ROW_H);

  return (
    <div style={{ userSelect: 'none', fontFamily: 'monospace' }}>
      <div {...gestures} style={{ position: 'relative', cursor: 'grab', touchAction: 'pan-y' }}>
        {/* Ruler: time since the left edge, and a dot for each mark or log */}
        <svg width={width} height={RULER_H} style={{ display: 'block', background: '#0a1628' }}>
          {ticks.map(t => (
            <text key={t} x={xOf(view.from + t) + 4} y={RULER_H - 5} fill="#94a3b8" fontSize={11}>{t === 0 ? '0' : shortTime(t)}</text>
          ))}
          {visibleMarks.map(m => {
            const selected = m === selectedMark;
            return (
              <circle key={m.seq} cx={xOf(m.ts)} cy={7} r={selected ? 6 : 4.5} fill={markColor(m)} data-tip={markTip(m)}
                stroke={selected ? '#fff' : 'none'} style={{ cursor: 'pointer' }}
                {...clickable(() => onSelectMark(selected ? null : m))} />
            );
          })}
        </svg>

        {/* Threads */}
        <div style={{ maxHeight: MAX_HEIGHT, overflowY: 'auto', overflowX: 'hidden', scrollbarGutter: 'stable' }}>
          <div ref={widthRef} style={{ position: 'relative' }}>
            <svg width={width} height={contentH} style={{ display: 'block' }}>
              {ticks.map(t => (
                <line key={t} x1={xOf(view.from + t)} x2={xOf(view.from + t)} y1={0} y2={contentH} stroke="#1e293b" />
              ))}
              {threads.map(t => (
                <g key={t.tid}>
                  <line x1={0} x2={width} y1={t.y + t.height} y2={t.y + t.height} stroke="#1e293b" />
                  <g data-tip={threadTip(t.tid, t.label)}>
                    <rect x={0} y={t.y} width={LABEL_W} height={t.height} fill="transparent" />
                    <text x={LABEL_W - 8} y={t.y + 16} textAnchor="end" fill="#cbd5e1" fontSize={12}>
                      {shortLabel(t.label)}
                    </text>
                    {cpu.has(t.tid) && (
                      <text x={LABEL_W - 8} y={t.y + 30} textAnchor="end" fill="#60a5fa" fontSize={11}>
                        {fmtCpu(cpu.get(t.tid)!)} CPU
                      </text>
                    )}
                  </g>
                </g>
              ))}
              {bars.map(({ span, x, y, w }) => {
                const key = spanKey(span);
                const selected = key === selectedKey;
                return (
                  <g key={`${key}:${span.depth}`}>
                    <rect x={x} y={y} width={w} height={ROW_H - 2} rx={2} fill={spanColor(span.cat, span.name)}
                      opacity={selected ? 1 : 0.85} stroke={selected ? '#fff' : 'none'} strokeWidth={1.5}
                      style={{ cursor: 'pointer' }}
                      onMouseEnter={e => setTooltip({ span, clientX: e.clientX, clientY: e.clientY })}
                      onMouseMove={e => setTooltip({ span, clientX: e.clientX, clientY: e.clientY })}
                      onMouseLeave={() => setTooltip(null)}
                      {...clickable(() => onSelectSpan(selected ? null : span))} />
                    {w > 30 && (
                      <text x={x + 4} y={y + ROW_H * 0.64} fill="#0f172a" fontSize={12} style={{ pointerEvents: 'none' }}>
                        {span.name.slice(0, Math.floor((w - 8) / 7.3))}
                      </text>
                    )}
                  </g>
                );
              })}
              {visibleMarks.map(m => (
                <line key={m.seq} x1={xOf(m.ts)} x2={xOf(m.ts)} y1={0} y2={contentH} style={{ pointerEvents: 'none' }}
                  stroke={m === selectedMark ? '#fff' : markColor(m)} opacity={m === selectedMark ? 1 : 0.45}
                  strokeWidth={m === selectedMark ? 2 : 1} />
              ))}
              {/* And another dot in the thread where it happened */}
              {visibleMarks.map(m => {
                const selected = m === selectedMark;
                return (
                  <circle key={m.seq} cx={xOf(m.ts)} cy={(rowTop.get(m.tid) ?? 0) + PAD} r={selected ? 6 : 4.5} fill={markColor(m)}
                    data-tip={markTip(m)} stroke={selected ? '#fff' : '#0f172a'} style={{ cursor: 'pointer' }}
                    {...clickable(() => onSelectMark(selected ? null : m))} />
                );
              })}
              {bars.length === 0 && (
                <text x={LABEL_W + plotW / 2} y={contentH / 2 + 4} textAnchor="middle" fill="#64748b" fontSize={12}>
                  {missing}
                </text>
              )}
            </svg>
          </div>
        </div>
        <CursorLines cursor={cursor} graph="timeline" left={LABEL_W} width={plotW} label={time.label} />
      </div>
      <TimeScrollbar time={time} left={LABEL_W} />
      {tooltip && <SpanTooltip tooltip={tooltip} />}
    </div>
  );
};

// ─── SpanTooltip ──────────────────────────────────────────────────────────────
const SpanTooltip: React.FC<{ tooltip: TooltipState }> = ({ tooltip }) => {
  const { span, clientX, clientY } = tooltip;
  const threadLabel = useThreadLabel();
  const duration = span.endNs - span.beginNs;
  const parts = span.cpuNs === undefined ? null : workAndWait(span.cpuNs, duration);
  const left = clientX + 16 + 260 > window.innerWidth ? clientX - 268 : clientX + 16;
  return (
    <div style={{
      position: 'fixed', left, top: clientY - 8,
      background: '#1e293b', border: '1px solid #334155',
      borderRadius: 7, padding: '9px 13px',
      fontSize: 12, fontFamily: 'monospace', color: '#e2e8f0',
      pointerEvents: 'none', zIndex: 9999, width: 252,
      boxShadow: '0 6px 24px rgba(0,0,0,0.55)',
    }}>
      <div style={{ fontWeight: 700, color: '#38bdf8', marginBottom: 6, wordBreak: 'break-all' }}>
        {span.name}
      </div>
      <TRow label="category" value={span.cat} />
      <TRow label="thread"   value={threadLabel(span.tid)} />
      <TRow label="depth"    value={String(span.depth)} />
      <TRow label="duration" value={fmtNs(duration)} valueColor="#4ade80" />
      {span.queuedNs !== undefined && <TRow label="in queue" value={fmtNs(Math.round(span.queuedNs))} valueColor="#f472b6" />}
      {parts && <TRow label="working"  value={parts.working} valueColor="#60a5fa" />}
      {parts && <TRow label="waiting"  value={parts.waiting} valueColor="#fbbf24" />}
      <div style={{ marginTop: 7, color: '#475569', fontSize: 10 }}>
        click to inspect · click again to deselect
      </div>
    </div>
  );
};

const TRow: React.FC<{ label: string; value: string; valueColor?: string }> = ({ label, value, valueColor }) => (
  <div style={{ display: 'flex', justifyContent: 'space-between', marginBottom: 3 }}>
    <span style={{ color: '#64748b' }}>{label}</span>
    <span style={{ color: valueColor ?? '#cbd5e1' }}>{value}</span>
  </div>
);
