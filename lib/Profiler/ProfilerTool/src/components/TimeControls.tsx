import React, { useRef } from 'react';
import type { TimeCursor } from '../hooks/useTimeCursor';
import type { TimeControl } from '../timeView';
import { centered, clampWindow, shortTime } from '../timeView';
import { Button } from './Section';

// The buttons over a graph: how much time it shows, and moving through it.
export const TimeControls: React.FC<React.PropsWithChildren<{ time: TimeControl; widths: number[]; cursor?: TimeCursor }>> = ({
  time, widths, cursor, children,
}) => {
  const { view, limits } = time;
  const width = view.to - view.from;
  const all = limits.to - limits.from;
  const zoom = (factor: number) => {
    const next = clampWindow(centered((view.from + view.to) / 2, width * factor), limits);
    time.setWidth(next.to - next.from);
  };
  const move = (part: number) => time.setView({ from: view.from + width * part, to: view.to + width * part });
  return (
    <div style={{ display: 'flex', gap: 6, marginBottom: 8, fontSize: 12, color: '#94a3b8', flexWrap: 'wrap', alignItems: 'center' }}>
      <Button data-tip="Move to earlier" aria-label="Earlier" disabled={view.from <= limits.from} onClick={() => move(-0.5)}>◀</Button>
      <Button data-tip="Move to later" aria-label="Later" disabled={view.to >= limits.to} onClick={() => move(0.5)}>▶</Button>
      <Button data-tip="See more time, in less detail. Also Ctrl + wheel" aria-label="Zoom out" onClick={() => zoom(2)}>−</Button>
      <Button data-tip="See less time, in more detail. Also Ctrl + wheel" aria-label="Zoom in" onClick={() => zoom(0.5)}>+</Button>
      {widths.map(w => (
        <Button key={w} active={Math.abs(width - w) < 1} data-tip={`Show ${name(w)}`} onClick={() => time.setWidth(w)}>{name(w)}</Button>
      ))}
      <Button active={Math.abs(width - all) < 1} data-tip="Show everything there is" onClick={() => time.setWidth(all)}>All</Button>
      <span style={{ marginLeft: 6 }}>
        {time.following ? `last ${shortTime(width)}` : `${shortTime(width)}, from ${time.label(view.from)}`}
      </span>
      <span style={{ flex: 1 }} />
      {cursor && cursor.pin !== null && (
        <Button data-tip="Remove the mark" style={{ borderColor: '#22d3ee', color: '#22d3ee' }}
          onClick={() => cursor.setPin(null, 'timeline')}>
          mark: {time.label(cursor.pin)} ×
        </Button>
      )}
      {children}
    </div>
  );
};

function name(ns: number): string {
  return ns >= 6e10 ? `${ns / 6e10} min` : shortTime(ns);
}

// Where the window is, within all there is. Drag it, or click somewhere else.
export const TimeScrollbar: React.FC<{ time: TimeControl; left: number }> = ({ time, left }) => {
  const { view, limits } = time;
  const track = useRef<HTMLDivElement>(null);
  const grabbed = useRef(0);  // ns from the pointer to the center of the window
  const all = Math.max(limits.to - limits.from, 1);
  const from = Math.max(0, (view.from - limits.from) / all);
  const to = Math.min(1, (view.to - limits.from) / all);
  const width = view.to - view.from;
  const useful = to - from < 0.999;

  const at = (e: React.PointerEvent) => {
    const box = track.current!.getBoundingClientRect();
    return limits.from + ((e.clientX - box.left) / box.width) * all;
  };
  return (
    <div
      ref={track} role="scrollbar" aria-label="Time" aria-orientation="horizontal" aria-controls=""
      aria-valuemin={0} aria-valuemax={100} aria-valuenow={Math.round(from * 100)}
      onPointerDown={e => {
        if (!useful) return;
        e.currentTarget.setPointerCapture(e.pointerId);
        const ts = at(e);
        const inside = ts >= view.from && ts <= view.to;
        grabbed.current = inside ? (view.from + view.to) / 2 - ts : 0;
        if (!inside) time.setView(centered(ts, width));
      }}
      onPointerMove={e => { if (useful && e.buttons & 1) time.setView(centered(at(e) + grabbed.current, width)); }}
      style={{
        position: 'relative', height: 14, marginLeft: left, marginTop: 6, borderRadius: 7, background: '#1e293b',
        cursor: useful ? 'grab' : 'default', touchAction: 'none', overflow: 'hidden', opacity: useful ? 1 : 0.4,
      }}
    >
      <div style={{
        position: 'absolute', top: 2, bottom: 2, borderRadius: 5, background: '#38bdf8', minWidth: 16,
        left: `min(${from * 100}%, calc(100% - 16px))`, width: `${(to - from) * 100}%`,
      }} />
    </div>
  );
};

// Shows or hides the bars that SNF adds by itself.
export const AutomaticToggle: React.FC<{ on: boolean; onChange: (on: boolean) => void }> = ({ on, onChange }) => (
  <Button active={on} aria-pressed={on} onClick={() => onChange(!on)}
    data-tip="Show also what SNF measures by itself: processing, timer, task, slot and job. Without them the bars of your TRACE_EVENT and the database queries remain">
    automatic bars
  </Button>
);
