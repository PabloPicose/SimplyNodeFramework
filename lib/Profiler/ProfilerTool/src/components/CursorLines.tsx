import React, { useSyncExternalStore } from 'react';
import type { GraphId, TimeCursor } from '../hooks/useTimeCursor';
import { shortTime } from '../timeView';

interface Props {
  cursor: TimeCursor;
  graph: GraphId;
  left: number;                    // of the plot, in pixels
  width: number;
  label: (ts: number) => string;
}

// The moment under the mouse, in this graph or in the other one, and the pinned one.
export const CursorLines: React.FC<Props> = ({ cursor, graph, left, width, label }) => {
  const hover = useSyncExternalStore(cursor.store.subscribe, cursor.store.get);
  const view = cursor.views[graph];
  const source = hover && cursor.views[hover.graph];
  const hoverTs = hover && source ? source.from + hover.part * (source.to - source.from) : null;

  const line = (ts: number, color: string, top: number, pinned: boolean) => {
    const part = (ts - view.from) / (view.to - view.from);
    const inside = part >= 0 && part <= 1;
    // Out of what this graph shows: say at which side, and how far.
    const text = inside ? label(ts)
      : part < 0 ? `◀ ${shortTime(view.from - ts)} before` : `${shortTime(ts - view.to)} after ▶`;
    const x = left + Math.max(0, Math.min(1, part)) * width;
    const toTheLeft = part > 0.75;
    return (
      <React.Fragment key={pinned ? 'pin' : 'hover'}>
        {inside && <div data-cursor={pinned ? 'pin' : 'hover'} style={{
          position: 'absolute', top: 0, bottom: 0, left: x - (pinned ? 1 : 0), width: pinned ? 2 : 1, background: color,
        }} />}
        <div style={{
          position: 'absolute', top, whiteSpace: 'nowrap', padding: '1px 6px', borderRadius: 4, fontSize: 12,
          ...(toTheLeft ? { right: `calc(100% - ${x - 6}px)` } : { left: x + 6 }),
          background: '#0f172ae0', color, border: `1px solid ${color}`,
        }}>{text}</div>
      </React.Fragment>
    );
  };

  return (
    <div style={{ position: 'absolute', inset: 0, pointerEvents: 'none', overflow: 'hidden' }}>
      {cursor.pin !== null && line(cursor.pin, '#22d3ee', 52, true)}
      {hoverTs !== null && line(hoverTs, '#cbd5e1', 28, false)}
    </div>
  );
};
