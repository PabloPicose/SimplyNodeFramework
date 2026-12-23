import React, { useMemo, useState } from 'react';
import type { MarkMessage, MemMessage } from '../hooks/useProfilerSocket';
import { useTimeGestures, useWidth } from '../hooks/useTimeControl';
import { markColor, markTitle } from '../markUtils';
import { samplesIn } from '../recording';
import type { TimeControl, TimeWindow } from '../timeView';
import { findPeak, highest as highOf, rulerTicks, shortTime } from '../timeView';
import { Button } from './Section';
import { TimeControls, TimeScrollbar } from './TimeControls';

interface Props {
  samples: MemMessage[];
  time: TimeControl;
  other?: TimeWindow;      // what the timeline shows, if it is not the same
  marks: MarkMessage[];
  selectedMark: MarkMessage | null;
  onSelectMark: (m: MarkMessage | null) => void;
  onGoTo: (ts: number) => void;
}

type Scale = 'fit' | 'zero' | 'log';

const SCALES: { key: Scale; label: string; help: string }[] = [
  { key: 'fit',  label: 'fit',    help: 'From the least to the most memory in this part of the time: shows small changes' },
  { key: 'zero', label: 'from 0', help: 'Starts at 0: shows how big the changes are compared with all the memory in use' },
  { key: 'log',  label: 'log',    help: 'Each line is several times the one below: shows a peak of 1 GB and changes of a few KB at once' },
];

const LABEL_W = 80, H = 230, TOP = 32, BOTTOM = 20;
const PLOT_H = H - TOP - BOTTOM;
const WIDTHS = [1e10, 3e10, 3e11];

function fmtBytes(n: number, digits = 1): string {
  if (n >= 1e9) return (n / 1e9).toFixed(digits) + ' GB';
  if (n >= 1e6) return (n / 1e6).toFixed(digits) + ' MB';
  if (n >= 1e3) return (n / 1e3).toFixed(digits) + ' KB';
  return Math.round(n) + ' B';
}

// Memory in use at `ts`, interpolated between the samples around it.
function bytesAt(samples: MemMessage[], ts: number): number {
  let lo = 0, hi = samples.length - 1;
  while (lo < hi) {
    const mid = (lo + hi) >> 1;
    if (samples[mid].ts < ts) lo = mid + 1; else hi = mid;
  }
  const next = samples[lo], prev = samples[Math.max(lo - 1, 0)];
  const range = next.ts - prev.ts;
  return range > 0 ? prev.bytes + (next.bytes - prev.bytes) * Math.min(1, (ts - prev.ts) / range) : next.bytes;
}

export const MemoryGraph: React.FC<Props> = ({
  samples, time, other, marks, selectedMark, onSelectMark, onGoTo,
}) => {
  const [showDots, setShowDots] = useState(true);
  const [scale, setScale] = useState<Scale>('fit');
  const [mouseX, setMouseX] = useState<number | null>(null);
  const [widthRef, width] = useWidth();
  const plotW = Math.max(width - LABEL_W, 1);
  const { view } = time;
  const viewWidth = view.to - view.from;
  const { clickable, ...gestures } = useTimeGestures(time, LABEL_W, plotW);
  const peak = useMemo(() => findPeak(samples), [samples]);

  const shown = useMemo(
    () => samplesIn(samples, view.from, view.to, 800, highOf),
    [samples, view.from, view.to]);

  if (!samples.length) return <div style={{ padding: 16, color: '#888' }}>No memory data yet…</div>;

  // Only what is in view decides the scale: a peak somewhere else does not flatten it.
  const toScale = (v: number) => scale === 'log' ? Math.log10(Math.max(v, 1)) : v;
  const fromScale = (v: number) => scale === 'log' ? 10 ** v : v;
  let low = Infinity, high = 0;
  for (const s of shown) { low = Math.min(low, s.bytes); high = Math.max(high, highOf(s)); }
  if (scale === 'zero' || low === Infinity) low = 0;
  let min = toScale(low), max = toScale(high);
  const room = (max - min) * 0.08 || Math.max(Math.abs(max) * 0.05, 1e-3);
  max += room;
  if (scale !== 'zero') min = Math.max(0, min - room);

  const xOf = (ts: number) => LABEL_W + ((ts - view.from) / viewWidth) * plotW;
  const yOf = (bytes: number) => TOP + PLOT_H - ((toScale(bytes) - min) / (max - min)) * PLOT_H;
  const inView = (ts: number) => ts >= view.from && ts <= view.to;
  const hasSample = (ts: number) => ts >= samples[0].ts && ts <= samples[samples.length - 1].ts;
  const lines = [0, 0.25, 0.5, 0.75, 1].map(part => fromScale(min + (max - min) * part));
  // As many decimals as needed to tell one line from the next.
  const digits = [1, 2, 3].find(d => new Set(lines.map(v => fmtBytes(v, d))).size === lines.length) ?? 3;

  const dots = new Map<string, { mark: MarkMessage; x: number }>();  // one per place and colour
  for (const m of marks) {
    if (m !== selectedMark && !showDots || !inView(m.ts) || !hasSample(m.ts)) continue;
    const x = xOf(m.ts);
    dots.set(m === selectedMark ? 'selected' : `${Math.round(x / 4)}:${markColor(m)}`, { mark: m, x });
  }

  const mouseTs = mouseX === null ? null : view.from + ((mouseX - LABEL_W) / plotW) * viewWidth;
  // What went up and down between two samples is drawn as a spike at the second.
  const points = shown.flatMap(s => {
    const x = xOf(s.ts).toFixed(1), end = `${x},${yOf(s.bytes).toFixed(1)}`;
    return highOf(s) > s.bytes ? [end, `${x},${yOf(highOf(s)).toFixed(1)}`, end] : [end];
  }).join(' ');
  const highest = shown.reduce<MemMessage | null>(
    (best, s) => inView(s.ts) && (!best || highOf(s) > highOf(best)) ? s : best, null);
  const peakX = peak?.known && inView(peak.ts) ? xOf(peak.ts) : null;

  return (
    <div style={{ userSelect: 'none', fontFamily: 'monospace' }}>
      <TimeControls time={time} widths={WIDTHS}>
        {peak && (
          <Button disabled={!peak.known} onClick={() => onGoTo(peak.ts)} style={{ borderColor: '#f87171', color: '#fca5a5' }}
            data-tip={peak.known
              ? 'The most memory in use at once since the application started. Click to go to that moment'
              : 'The most memory in use at once since the application started. It was before the oldest data of this page'}>
            peak {fmtBytes(peak.bytes)} {peak.known ? `· ${time.label(peak.ts)}` : '· earlier'}
          </Button>
        )}
        <Button active={showDots} data-tip="Show or hide the dots of Events" onClick={() => setShowDots(d => !d)}>dots</Button>
        {SCALES.map(s => (
          <Button key={s.key} active={scale === s.key} data-tip={s.help} onClick={() => setScale(s.key)}>{s.label}</Button>
        ))}
      </TimeControls>

      <div ref={widthRef}>
        <div {...gestures} style={{ cursor: 'grab', touchAction: 'pan-y' }}>
          <svg width={width} height={H} style={{ display: 'block' }} aria-label="Memory in use"
            onMouseMove={e => {
              const x = e.clientX - e.currentTarget.getBoundingClientRect().left;
              setMouseX(x >= LABEL_W ? x : null);
            }}
            onMouseLeave={() => setMouseX(null)}>
            <defs>
              <clipPath id="snf-memory-clip"><rect x={LABEL_W} y={0} width={plotW} height={H} /></clipPath>
            </defs>
            {lines.map(v => (
              <g key={v}>
                <line x1={LABEL_W} x2={width} y1={yOf(v)} y2={yOf(v)} stroke="#1e293b" />
                <text x={LABEL_W - 6} y={yOf(v) + 4} textAnchor="end" fill="#94a3b8" fontSize={11}>{fmtBytes(v, digits)}</text>
              </g>
            ))}
            {rulerTicks(viewWidth, plotW).map(t => (
              <text key={t} x={xOf(view.from + t) + 4} y={H - 5} fill="#94a3b8" fontSize={11}>{t === 0 ? '0' : shortTime(t)}</text>
            ))}
            <g clipPath="url(#snf-memory-clip)">
              {other && (
                <rect x={xOf(other.from)} y={TOP} width={Math.max(2, xOf(other.to) - xOf(other.from))} height={PLOT_H}
                  fill="#38bdf8" fillOpacity={0.1} style={{ pointerEvents: 'none' }} />
              )}
              <polyline points={points}
                fill="none" stroke="#34d399" strokeWidth={2} />
              {peakX !== null && (
                <g style={{ pointerEvents: 'none' }}>
                  <line x1={peakX} x2={peakX} y1={TOP} y2={TOP + PLOT_H} stroke="#f87171" strokeDasharray="4 3" />
                  <text x={peakX + (peakX > width - 130 ? -6 : 6)} y={14} textAnchor={peakX > width - 130 ? 'end' : 'start'}
                    fill="#fca5a5" fontSize={12}>▼ peak {fmtBytes(peak!.bytes)}</text>
                </g>
              )}
              {!highest && (
                <text x={LABEL_W + plotW / 2} y={TOP + PLOT_H / 2} textAnchor="middle" fill="#64748b" fontSize={12}>
                  No memory data of this moment: the application remembers the last 10 minutes before the page was opened
                </text>
              )}
              {highest && (
                <g style={{ pointerEvents: 'none' }}>
                  <circle cx={xOf(highest.ts)} cy={yOf(highOf(highest))} r={3} fill="#fff" />
                  <text x={xOf(highest.ts)} y={yOf(highOf(highest)) - 7} fill="#e2e8f0" fontSize={11}
                    textAnchor={xOf(highest.ts) > width - 60 ? 'end' : xOf(highest.ts) < LABEL_W + 60 ? 'start' : 'middle'}>
                    max {fmtBytes(highOf(highest), digits)}
                  </text>
                </g>
              )}
              {[...dots.values()].map(({ mark, x }) => {
                const selected = mark === selectedMark;
                return (
                  <g key={mark.seq} data-tip={markTitle(mark)} style={{ cursor: 'pointer' }}
                    {...clickable(() => onSelectMark(selected ? null : mark))}>
                    {selected && <line x1={x} x2={x} y1={TOP} y2={TOP + PLOT_H} stroke="#fff" />}
                    <circle cx={x} cy={yOf(bytesAt(samples, mark.ts))} r={selected ? 6 : 4.5} fill={markColor(mark)}
                      stroke={selected ? '#fff' : '#0f172a'} />
                  </g>
                );
              })}
              {mouseX !== null && mouseTs !== null && hasSample(mouseTs) && (
                <g style={{ pointerEvents: 'none' }}>
                  <line x1={mouseX} x2={mouseX} y1={TOP} y2={TOP + PLOT_H} stroke="#64748b" />
                  <text x={mouseX + (mouseX > width - 200 ? -6 : 6)} y={TOP + 12} textAnchor={mouseX > width - 200 ? 'end' : 'start'}
                    fill="#6ee7b7" fontSize={12}>{fmtBytes(bytesAt(samples, mouseTs))} · {time.label(mouseTs)}</text>
                </g>
              )}
            </g>
          </svg>
        </div>
      </div>
      <TimeScrollbar time={time} left={LABEL_W} />
    </div>
  );
};
