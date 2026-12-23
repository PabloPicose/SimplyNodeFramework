import type React from 'react';
import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type { TimeControl, TimeWindow } from '../timeView';
import { centered, clampWindow, shortTime, zoomed } from '../timeView';

// A window that follows the newest data until the user moves it. Moving it pauses
// the page: otherwise what one is looking at would soon be gone.
export function useLiveTime(
  defaultWidth: number, limits: TimeWindow, paused: boolean, pause: () => void,
): TimeControl & { follow: () => void } {
  const [width, setWidthState] = useState(defaultWidth);
  const [fixed, setFixed] = useState<TimeWindow | null>(null);
  const following = !paused || fixed === null;
  const view = following ? { from: limits.to - width, to: limits.to } : fixed;
  return {
    view, limits, following,
    setView: w => {
      setFixed(clampWindow(w, limits));
      setWidthState(w.to - w.from);
      pause();
    },
    setWidth: ns => {
      setWidthState(ns);
      if (!following) setFixed(clampWindow(centered((view.from + view.to) / 2, ns), limits));
    },
    label: ts => limits.to - ts < 1e6 ? 'now' : `${shortTime(limits.to - ts)} ago`,
    follow: () => setFixed(null),
  };
}

// A window over data that does not change.
export function useFixedTime(initialWidth: number, endNs: number, label: (ts: number) => string): TimeControl {
  const limits = useMemo(() => ({ from: 0, to: Math.max(endNs, 1) }), [endNs]);
  const [view, setViewState] = useState(() => clampWindow({ from: endNs - initialWidth, to: endNs }, limits));
  return {
    view, limits, following: false, label,
    setView: w => setViewState(clampWindow(w, limits)),
    setWidth: ns => setViewState(v => clampWindow(centered((v.from + v.to) / 2, ns), limits)),
  };
}

// The width of an element, kept up to date.
export function useWidth(): [(element: HTMLElement | null) => void, number] {
  const [width, setWidth] = useState(0);
  const observer = useRef<ResizeObserver | null>(null);
  const ref = useCallback((element: HTMLElement | null) => {
    observer.current?.disconnect();
    observer.current = null;
    if (!element) return;
    observer.current = new ResizeObserver(entries => setWidth(Math.floor(entries[0].contentRect.width)));
    observer.current.observe(element);
  }, []);
  return [ref, width];
}

// Drag to move, Ctrl + wheel to zoom at the mouse, sideways wheel to move. The plot
// goes from `left` to `left + width` pixels inside the element.
export function useTimeGestures(
  time: TimeControl, left: number, width: number,
  onBackground: (ts: number) => void, onHover: (part: number | null) => void,
) {
  const [element, ref] = useState<HTMLElement | null>(null);
  const latest = useRef({ time, left, width });
  useEffect(() => { latest.current = { time, left, width }; });
  const drag = useRef<{ x: number; view: TimeWindow; moved: boolean; action: (() => void) | null } | null>(null);
  const pressed = useRef<(() => void) | null>(null);  // set by the element, just before the graph gets the event

  // React listens to the wheel passively: it could not stop the browser's own zoom.
  useEffect(() => {
    if (!element) return;
    const wheel = (e: WheelEvent) => {
      const { time, left, width } = latest.current;
      const { view } = time;
      const span = view.to - view.from;
      if (e.ctrlKey || e.metaKey) {
        e.preventDefault();
        const factor = Math.exp(Math.max(-100, Math.min(100, e.deltaY)) * 0.003);
        if (time.following) {
          // The newest data stays at the right edge.
          const next = clampWindow(zoomed(view, factor, view.to), time.limits);
          time.setWidth(next.to - next.from);
          return;
        }
        const x = (e.clientX - element.getBoundingClientRect().left - left) / Math.max(width, 1);
        time.setView(zoomed(view, factor, view.from + Math.max(0, Math.min(1, x)) * span));
      } else {
        const sideways = e.shiftKey ? e.deltaY || e.deltaX : e.deltaX;
        if (Math.abs(sideways) < 1) return;
        e.preventDefault();
        const move = (sideways / Math.max(width, 1)) * span;
        time.setView({ from: view.from + move, to: view.to + move });
      }
    };
    element.addEventListener('wheel', wheel, { passive: false });
    return () => element.removeEventListener('wheel', wheel);
  }, [element]);

  return {
    ref,
    onPointerDown: (e: React.PointerEvent) => {
      if (e.button === 0) drag.current = { x: e.clientX, view: time.view, moved: false, action: pressed.current };
      pressed.current = null;
    },
    onPointerLeave: () => onHover(null),
    onPointerMove: (e: React.PointerEvent) => {
      const part = (e.clientX - e.currentTarget.getBoundingClientRect().left - left) / Math.max(width, 1);
      onHover(part >= 0 && part <= 1 ? part : null);
      const d = drag.current;
      if (!d || !(e.buttons & 1)) return;
      const pixels = e.clientX - d.x;
      if (!d.moved) {
        if (Math.abs(pixels) < 5) return;  // still a click
        d.moved = true;
        e.currentTarget.setPointerCapture(e.pointerId);
      }
      const move = -(pixels / Math.max(width, 1)) * (d.view.to - d.view.from);
      time.setView({ from: d.view.from + move, to: d.view.to + move });
    },
    onPointerUp: (e: React.PointerEvent) => {
      const d = drag.current;
      drag.current = null;
      if (!d || d.moved) return;
      if (d.action) return d.action();
      // With the view of when it was pressed: it is what the user saw.
      const part = (d.x - e.currentTarget.getBoundingClientRect().left - left) / Math.max(width, 1);
      if (part >= 0 && part <= 1) onBackground(d.view.from + part * (d.view.to - d.view.from));
    },
    onPointerCancel: () => { drag.current = null; },
    // For what can be clicked. Live, it moves: a normal click would be lost when it is
    // no longer under the mouse on releasing the button.
    clickable: (action: () => void) => ({
      onPointerDown: (e: React.PointerEvent) => { if (e.button === 0) pressed.current = action; },
    }),
  };
}
