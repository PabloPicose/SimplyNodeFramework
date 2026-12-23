import React, { useMemo, useState, useEffect, useRef } from 'react';
import type { CompleteSpan } from '../spanUtils';
import { fmtNs, spanColor, spanKey } from '../spanUtils';
import type { MarkMessage } from '../hooks/useProfilerSocket';
import { markColor, markTitle } from '../markUtils';
import { useThreadLabel } from '../threads';

interface Props {
  completeSpans: CompleteSpan[];
  selectedSpan: CompleteSpan | null;
  onSelectSpan: (s: CompleteSpan | null) => void;
  marks: MarkMessage[];
  selectedMark: MarkMessage | null;
  onSelectMark: (m: MarkMessage | null) => void;
  range?: { from: number; to: number };  // shown exactly; by default, that of the spans
}

interface TooltipState {
  span: CompleteSpan;
  clientX: number;
  clientY: number;
}

const ROW_H          = 22;
const LABEL_W        = 88;
const MIN_W          = 2;
const PAD_TOP        = 6;
const PAD_BOT        = 8;
const RULER_H        = 20;
const OVERVIEW_H     = 14;
const VISIBLE_H      = 370;   // fixed SVG viewport height
const SVG_W          = 900;
const ZOOM_MAX       = 50;
const SLIDER_COL_W   = 26;    // width of each right-side slider column

// Content visible height = room between ruler and overview strip
const CONTENT_VIS_H  = VISIBLE_H - RULER_H - OVERVIEW_H - 4;

// What fits in LABEL_W.
function shortLabel(label: string): string {
  return label.length > 13 ? label.slice(0, 12) + '…' : label;
}

function niceInterval(viewRangeNs: number): number {
  const rough = viewRangeNs / 6;
  const mag   = Math.pow(10, Math.floor(Math.log10(Math.max(rough, 1))));
  const norm  = rough / mag;
  return (norm < 2 ? 1 : norm < 5 ? 2 : 5) * mag;
}

export const TraceTimeline: React.FC<Props> = ({
  completeSpans, selectedSpan, onSelectSpan, marks, selectedMark, onSelectMark, range,
}) => {
  const threadLabel = useThreadLabel();
  const [tooltip,    setTooltip]   = useState<TooltipState | null>(null);
  const [zoom,       setZoom]      = useState(1);    // 1=all; ZOOM_MAX=1/ZOOM_MAX of range
  const [panPct,     setPanPct]    = useState(1.0);  // 0=oldest 1=live
  const [vertOffset, setVertOffset] = useState(0);   // px scroll into thread rows

  // ── Derived data ─────────────────────────────────────────────────────────
  // The main thread first, then those named by the application, then the pools of SNF.
  const tids = useMemo(() => {
    const rank = (label: string) => label === 'main' ? 0 : /^(pool|task)-\d+$/.test(label) ? 2 : 1;
    return [...new Set(completeSpans.map(s => s.tid))]
      .map(tid => ({ tid, label: threadLabel(tid) }))
      .sort((a, b) => rank(a.label) - rank(b.label) ||
        a.label.localeCompare(b.label, 'en', { numeric: true }) || a.tid - b.tid)
      .map(t => t.tid);
  }, [completeSpans, threadLabel]);

  const maxDepthPerTid = useMemo(() => {
    const m = new Map<number, number>();
    for (const s of completeSpans) m.set(s.tid, Math.max(m.get(s.tid) ?? 0, s.depth));
    return m;
  }, [completeSpans]);

  // threadBaseY — y=0 is the top of the scrollable content group (not SVG root)
  const { threadBaseY, contentH } = useMemo(() => {
    const base = new Map<number, number>();
    let y = 0;
    for (const tid of tids) {
      base.set(tid, y);
      const maxD = maxDepthPerTid.get(tid) ?? 0;
      y += PAD_TOP + (maxD + 1) * ROW_H + PAD_BOT;
    }
    return { threadBaseY: base, contentH: y };
  }, [tids, maxDepthPerTid]);

  const maxVertOffset = Math.max(0, contentH - CONTENT_VIS_H);
  // clamp vertOffset if content shrank (new data collapsed a thread)
  const safeVertOffset = Math.min(vertOffset, maxVertOffset);

  const spansRange = useMemo(() => {
    let from = completeSpans[0]?.beginNs ?? 0, to = completeSpans[0]?.endNs ?? 1;
    for (const s of completeSpans) { from = Math.min(from, s.beginNs); to = Math.max(to, s.endNs); }
    return { from, to };
  }, [completeSpans]);
  const { from: minTs, to: maxTs } = range ?? spansRange;
  const totalRangeNs = maxTs - minTs || 1;

  // Pre-group by tid — avoids O(n) filter inside the render for every thread
  const spansByTid = useMemo(() => {
    const m = new Map<number, CompleteSpan[]>();
    for (const s of completeSpans) {
      const arr = m.get(s.tid);
      if (arr) arr.push(s); else m.set(s.tid, [s]);
    }
    return m;
  }, [completeSpans]);

  // ── Time viewport ─────────────────────────────────────────────────────────
  const canPan      = zoom > 1 + 1e-9;
  const autoFollow  = !canPan || panPct >= 1.0;
  const viewDurNs   = totalRangeNs / zoom;
  const viewStartNs = autoFollow
    ? Math.max(minTs, maxTs - viewDurNs)
    : minTs + panPct * Math.max(0, totalRangeNs - viewDurNs);
  const viewEndNs   = viewStartNs + viewDurNs;
  const viewRangeNs = viewEndNs - viewStartNs || 1;

  const chartW = SVG_W - LABEL_W - 8;

  // ── Ruler ticks ───────────────────────────────────────────────────────────
  const ticks = useMemo(() => {
    const interval  = niceInterval(viewRangeNs);
    const firstTick = Math.ceil(viewStartNs / interval) * interval;
    const result: number[] = [];
    for (let t = firstTick; t <= viewEndNs + interval; t += interval) result.push(t);
    return result;
  }, [viewStartNs, viewEndNs, viewRangeNs]);

  const xForTs       = (ts: number) => LABEL_W + ((ts - viewStartNs) / viewRangeNs) * chartW;
  const selectedKey  = selectedSpan ? spanKey(selectedSpan) : null;

  // Canvas overview — draw with 2D canvas instead of thousands of SVG rects
  const overviewCanvasRef = useRef<HTMLCanvasElement>(null);
  useEffect(() => {
    const canvas = overviewCanvasRef.current;
    if (!canvas) return;
    const ctx = canvas.getContext('2d');
    if (!ctx) return;
    ctx.clearRect(0, 0, canvas.width, canvas.height);
    for (const s of completeSpans) {
      const x = ((s.beginNs - minTs) / totalRangeNs) * chartW;
      const w = Math.max(1, ((s.endNs - s.beginNs) / totalRangeNs) * chartW);
      ctx.fillStyle = spanColor(s.cat, s.name);
      ctx.globalAlpha = 0.7;
      ctx.fillRect(x, 0, w, OVERVIEW_H - 4);
    }
    if (canPan) {
      const vx = ((viewStartNs - minTs) / totalRangeNs) * chartW;
      const vw = Math.max(4, ((viewEndNs - viewStartNs) / totalRangeNs) * chartW);
      ctx.globalAlpha = 0.55;
      ctx.fillStyle = '#000';
      ctx.fillRect(0, 0, vx, OVERVIEW_H - 4);
      ctx.fillRect(vx + vw, 0, chartW - vx - vw, OVERVIEW_H - 4);
      ctx.globalAlpha = 1;
      ctx.strokeStyle = '#38bdf8';
      ctx.lineWidth = 1.5;
      ctx.strokeRect(vx + 0.75, 0.75, Math.max(2, vw - 1.5), OVERVIEW_H - 5.5);
    }
  }, [completeSpans, minTs, totalRangeNs, chartW, canPan, viewStartNs, viewEndNs]);

  // SVG y-coordinates for fixed sections
  const contentGroupY = RULER_H - safeVertOffset;  // translate so rows appear in RULER_H..RULER_H+CONTENT_VIS_H
  const overviewY     = VISIBLE_H - OVERVIEW_H - 1;

  if (!completeSpans.length) {
    return <div style={{ padding: 16, color: '#888' }}>{range ? 'Nothing measured here' : 'No trace data yet…'}</div>;
  }

  const canScroll = maxVertOffset > 0;

  return (
    <div style={{ position: 'relative', display: 'inline-block', userSelect: 'none' }}>

      {/* ── SVG + right-side sliders ──────────────────────────────────── */}
      <div style={{ display: 'flex', alignItems: 'flex-start', gap: 4 }}>

        <svg
          width={SVG_W}
          height={VISIBLE_H}
          style={{ display: 'block', fontFamily: 'monospace', fontSize: 11, flexShrink: 0 }}
          onClick={() => onSelectSpan(null)}
        >
          <defs>
            {/* clips span rects to chart area (no label bleed, no overflow past overview) */}
            <clipPath id="snf-chart-clip">
              <rect x={LABEL_W} y={RULER_H} width={chartW + 1} height={CONTENT_VIS_H} />
            </clipPath>
            {/* the same for the bars, in the coordinates of the group that scrolls */}
            <clipPath id="snf-bars-clip">
              <rect x={LABEL_W} y={0} width={chartW + 1} height={contentH} />
            </clipPath>
            {/* clips ruler labels */}
            <clipPath id="snf-ruler-clip">
              <rect x={LABEL_W} y={0} width={chartW + 1} height={RULER_H} />
            </clipPath>
            {/* clips scrollable thread content (backgrounds + spans + labels) */}
            <clipPath id="snf-content-clip">
              <rect x={0} y={RULER_H} width={SVG_W} height={CONTENT_VIS_H} />
            </clipPath>
          </defs>

          {/* ── Ruler ──────────────────────────────────────────────── */}
          <rect x={0} y={0} width={SVG_W} height={RULER_H} fill="#0a1628" />
          <line x1={LABEL_W} y1={RULER_H - 1} x2={SVG_W} y2={RULER_H - 1}
            stroke="#334155" strokeWidth={1} />
          <g clipPath="url(#snf-ruler-clip)">
            {ticks.map(t => (
              <text key={t} x={xForTs(t) + 3} y={RULER_H - 5} fill="#475569" fontSize={9}>
                +{fmtNs(Math.round(t - minTs))}
              </text>
            ))}
          </g>

          {/* ── Tick grid lines (clipped to chart area) ─────────────── */}
          <g clipPath="url(#snf-chart-clip)">
            {ticks.map(t => (
              <line key={t}
                x1={xForTs(t)} y1={RULER_H}
                x2={xForTs(t)} y2={RULER_H + CONTENT_VIS_H}
                stroke="#1e293b" strokeWidth={1} strokeDasharray="2,5" />
            ))}
          </g>

          {/* ── Thread content (scrolls vertically) ─────────────────── */}
          <g clipPath="url(#snf-content-clip)">
            <g transform={`translate(0, ${contentGroupY})`}>

              {/* Thread band backgrounds + labels */}
              {tids.map(tid => {
                const baseY = threadBaseY.get(tid) ?? 0;
                const maxD  = maxDepthPerTid.get(tid) ?? 0;
                const sectH = PAD_TOP + (maxD + 1) * ROW_H + PAD_BOT;
                return (
                  <g key={`bg-${tid}`}>
                    <rect x={LABEL_W} y={baseY} width={chartW}
                      height={sectH - PAD_BOT / 2} fill="#0d1b2a" rx={2} />
                    <line x1={0} y1={baseY + sectH - PAD_BOT / 2}
                      x2={SVG_W} y2={baseY + sectH - PAD_BOT / 2}
                      stroke="#1e293b" strokeWidth={1} />
                    <text x={LABEL_W - 4} y={baseY + PAD_TOP + ROW_H * 0.7}
                      textAnchor="end" fill="#64748b" fontSize={10}
                      data-tip={`Thread "${threadLabel(tid)}". Name yours with SNF_PROFILER_THREAD_NAME`}>
                      {shortLabel(threadLabel(tid))}
                    </text>
                  </g>
                );
              })}

              {/* Span rectangles (also clip to chart area x-axis) */}
              <g clipPath="url(#snf-bars-clip)">
                {tids.map(tid => {
                  const baseY    = threadBaseY.get(tid) ?? 0;
                  const rowSpans = (spansByTid.get(tid) ?? []).filter(s =>
                    s.tid === tid && s.endNs >= viewStartNs && s.beginNs <= viewEndNs);
                  return (
                    <g key={`spans-${tid}`}>
                      {rowSpans.map((s, i) => {
                        const sx    = xForTs(s.beginNs);
                        const sw    = Math.max(MIN_W, ((s.endNs - s.beginNs) / viewRangeNs) * chartW);
                        const sy    = baseY + PAD_TOP + s.depth * ROW_H;
                        const color = spanColor(s.cat, s.name);
                        const key   = spanKey(s);
                        const sel   = key === selectedKey;
                        return (
                          <g key={i}>
                            <rect
                              x={sx} y={sy} width={sw} height={ROW_H - 2}
                              fill={color} rx={2}
                              opacity={sel ? 1.0 : 0.82}
                              stroke={sel ? '#fff' : 'none'}
                              strokeWidth={sel ? 1.5 : 0}
                              style={{ cursor: 'pointer' }}
                              onMouseEnter={e => setTooltip({ span: s, clientX: e.clientX, clientY: e.clientY })}
                              onMouseMove={e  => setTooltip(t => t ? { ...t, clientX: e.clientX, clientY: e.clientY } : null)}
                              onMouseLeave={  () => setTooltip(null)}
                              onClick={e      => { e.stopPropagation(); onSelectSpan(sel ? null : s); }}
                            />
                            {sw > 28 && (
                              <text x={sx + 3} y={sy + ROW_H * 0.68}
                                fill="rgba(0,0,0,0.75)" fontSize={10}
                                style={{ pointerEvents: 'none', userSelect: 'none' }}>
                                {s.name.slice(0, Math.floor((sw - 6) / 6.5))}
                              </text>
                            )}
                          </g>
                        );
                      })}
                    </g>
                  );
                })}
              </g>

            </g>
          </g>

          {/* ── Marks and logs: a line across every thread, a dot in the ruler ── */}
          {marks.filter(m => m.ts >= viewStartNs && m.ts <= viewEndNs).map(m => {
            const x = xForTs(m.ts);
            const sel = m === selectedMark;
            return (
              <g key={m.seq} style={{ cursor: 'pointer' }}
                onClick={e => { e.stopPropagation(); onSelectMark(sel ? null : m); }}>
                <title>{markTitle(m)}</title>
                <line x1={x} y1={6} x2={x} y2={RULER_H + CONTENT_VIS_H}
                  stroke={sel ? '#fff' : markColor(m)} strokeWidth={sel ? 1.5 : 1}
                  opacity={sel ? 1 : 0.55} style={{ pointerEvents: 'none' }} />
                <circle cx={x} cy={6} r={sel ? 5 : 4} fill={markColor(m)}
                  stroke={sel ? '#fff' : 'none'} strokeWidth={1} />
              </g>
            );
          })}

          {/* ── Overview strip (fixed at bottom) — canvas for perf ──── */}
          <rect x={0} y={overviewY} width={SVG_W} height={OVERVIEW_H + 1} fill="#060d1a" />
          <line x1={0} y1={overviewY} x2={SVG_W} y2={overviewY} stroke="#1e293b" strokeWidth={1} />
          <foreignObject x={LABEL_W} y={overviewY + 2} width={chartW} height={OVERVIEW_H - 4}>
            <canvas
              ref={overviewCanvasRef}
              width={chartW}
              height={OVERVIEW_H - 4}
              style={{ display: 'block' }}
            />
          </foreignObject>
        </svg>

        {/* ── Right-side sliders ─────────────────────────────────────── */}
        <div style={{ display: 'flex', gap: 4 }}>

          {/* Zoom (time axis) */}
          <SliderColumn
            label="Z" min={1} max={ZOOM_MAX} step={0.5}
            value={zoom} height={VISIBLE_H}
            title="Zoom: see less time, in more detail"
            onChange={z => { setZoom(z); if (z <= 1 + 1e-9) setPanPct(1); }}
          />

          {/* Vertical thread scroll */}
          <SliderColumn
            label="S" min={0} max={maxVertOffset} step={1}
            value={safeVertOffset} height={VISIBLE_H}
            disabled={!canScroll}
            title="Scroll through the threads"
            onChange={setVertOffset}
            inverted   /* top of slider = offset 0 = scroll to top */
          />
        </div>
      </div>

      {/* ── Horizontal pan slider ────────────────────────────────────── */}
      <div style={{ paddingLeft: LABEL_W, paddingRight: (SLIDER_COL_W + 4) * 2 + 8, marginTop: 4 }}>
        <input
          type="range" min={0} max={1000}
          value={Math.round(panPct * 1000)}
          disabled={!canPan}
          style={{
            width: '100%', display: 'block',
            cursor: canPan ? 'pointer' : 'default',
            accentColor: '#38bdf8',
            opacity: canPan ? 1 : 0.35,
          }}
          onChange={e => setPanPct(Number(e.target.value) / 1000)}
        />
        <div style={{
          display: 'flex', justifyContent: 'space-between',
          fontSize: 10, color: '#475569', marginTop: 2,
        }}>
          <span>+{fmtNs(Math.round(viewStartNs - minTs))}</span>
          <span style={{ color: autoFollow && !range ? '#4ade80' : '#94a3b8' }}>
            {range && !canPan ? fmtNs(Math.round(viewRangeNs)) : autoFollow && !range ? '● live' : `${zoom.toFixed(1)}×  ·  ${fmtNs(viewRangeNs)} window`}
          </span>
          <span>+{fmtNs(Math.round(viewEndNs - minTs))}</span>
        </div>
      </div>

      {tooltip && <SpanTooltip tooltip={tooltip} />}
    </div>
  );
};

// ─── SliderColumn ─────────────────────────────────────────────────────────────
// A labelled vertical range input in a fixed-width column.
interface SliderColumnProps {
  label: string;
  min: number; max: number; step: number; value: number;
  height: number;
  disabled?: boolean;
  title?: string;
  inverted?: boolean;   // flip so max is at top
  onChange: (v: number) => void;
}
const SliderColumn: React.FC<SliderColumnProps> = ({
  min, max, step, value, height, disabled, title, inverted, onChange,
}) => {
  const trackLen = height - 24; // leave 12px top + 12px bottom for labels
  // When inverted, we flip the value so the thumb at top = min offset = top of threads
  const sliderVal = inverted ? max - value + min : value;
  return (
    <div
      data-tip={title}
      style={{
        width: SLIDER_COL_W,
        height,
        display: 'flex',
        flexDirection: 'column',
        alignItems: 'center',
        justifyContent: 'space-between',
        opacity: disabled ? 0.3 : 1,
      }}
    >
      <span style={{ fontSize: 9, color: '#475569', lineHeight: 1, marginTop: 2 }}>
        {inverted ? '↑' : '+'}
      </span>
      <div style={{ flex: 1, display: 'flex', alignItems: 'center', justifyContent: 'center', overflow: 'hidden' }}>
        <input
          type="range" min={min} max={max} step={step}
          value={sliderVal}
          disabled={disabled}
          style={{
            width: trackLen,
            height: 20,
            transform: 'rotate(90deg)',
            cursor: disabled ? 'default' : 'pointer',
            accentColor: inverted ? '#a78bfa' : '#38bdf8',
            flexShrink: 0,
          }}
          onChange={e => {
            const v = Number(e.target.value);
            onChange(inverted ? max - v + min : v);
          }}
        />
      </div>
      <span style={{ fontSize: 9, color: '#475569', lineHeight: 1, marginBottom: 2 }}>
        {inverted ? '↓' : '−'}
      </span>
    </div>
  );
};

// ─── SpanTooltip ──────────────────────────────────────────────────────────────
const SpanTooltip: React.FC<{ tooltip: TooltipState }> = ({ tooltip }) => {
  const { span, clientX, clientY } = tooltip;
  const threadLabel = useThreadLabel();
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
      <TRow label="duration" value={fmtNs(span.endNs - span.beginNs)} valueColor="#4ade80" />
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
