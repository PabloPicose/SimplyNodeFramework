import { useState } from 'react';
import type { TimeWindow } from '../timeView';

export type GraphId = 'timeline' | 'memory';

// Where the mouse is: which graph, and how far from its left edge (0 to 1). Kept out
// of the React state so that moving the mouse only draws the lines again.
export class HoverStore {
  private hover: { graph: GraphId; part: number } | null = null;
  private listeners = new Set<() => void>();

  get = () => this.hover;
  set = (hover: { graph: GraphId; part: number } | null) => {
    if (hover === this.hover) return;
    this.hover = hover;
    this.listeners.forEach(f => f());
  };
  subscribe = (f: () => void) => {
    this.listeners.add(f);
    return () => { this.listeners.delete(f); };
  };
}

// A moment shown in both graphs: the one under the mouse, and one that stays.
export interface TimeCursor {
  store: HoverStore;
  views: Record<GraphId, TimeWindow>;
  pin: number | null;
  setPin: (ts: number | null, from: GraphId) => void;
}

export function useTimeCursor(
  views: Record<GraphId, TimeWindow>, onPin: (ts: number, from: GraphId) => void,
): TimeCursor {
  const [store] = useState(() => new HoverStore());
  const [pin, setPinState] = useState<number | null>(null);
  return {
    store, views, pin,
    setPin: (ts, from) => {
      setPinState(ts);
      if (ts !== null) onPin(ts, from);
    },
  };
}
