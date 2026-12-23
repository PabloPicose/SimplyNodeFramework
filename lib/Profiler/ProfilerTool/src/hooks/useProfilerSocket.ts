import { useState, useEffect, useRef, useCallback } from 'react';

// One trace event. Events arrive in batches: {"type":"spans","events":[...]}.
// Every "ts" in the stream is in nanoseconds.
export interface SpanMessage {
  ts: number;
  tid: number;
  cat: string;
  name: string;
  ph: 'B' | 'E' | 'X' | 'I';
  bytes?: number;  // allocation size, ALLOC events only
}

interface SpansMessage {
  type: 'spans';
  dropped: number;  // events lost on the server since the previous message
  events: SpanMessage[];
}

export interface MemMessage {
  type: 'mem';
  ts: number;
  live: number;
  bytes: number;
  peak: number;
}

export interface SysMessage {
  type: 'sys';
  ts: number;
  cpu: number[];
  ram_used: number;
  ram_free: number;
  net: Record<string, { rx_Bps: number; tx_Bps: number }>;
}

export interface UseProfilerSocketResult {
  spans: SpanMessage[];
  memSamples: MemMessage[];
  sysSamples: SysMessage[];
  connected: boolean;
  droppedEvents: number;  // total events lost on the server (ring buffer full)
}

const MAX_SPANS   = 8000;
const MAX_SAMPLES = 300;
// Same host and port that served the page (with `npm run dev`, Vite proxies /ws).
const WS_URL      = `${window.location.protocol === 'https:' ? 'wss' : 'ws'}://${window.location.host}/ws`;
const FLUSH_MS    = 100;   // batch messages → max 10 React re-renders/sec

export function useProfilerSocket(): UseProfilerSocketResult {
  const [spans,      setSpans]      = useState<SpanMessage[]>([]);
  const [memSamples, setMemSamples] = useState<MemMessage[]>([]);
  const [sysSamples, setSysSamples] = useState<SysMessage[]>([]);
  const [connected,  setConnected]  = useState(false);
  const [droppedEvents, setDroppedEvents] = useState(0);

  const wsRef      = useRef<WebSocket | null>(null);
  const retryDelay = useRef(1000);
  const retryTimer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const mounted    = useRef(true);

  // Accumulate incoming messages here; drain every FLUSH_MS
  const spanBuf = useRef<SpanMessage[]>([]);
  const memBuf  = useRef<MemMessage[]>([]);
  const sysBuf  = useRef<SysMessage[]>([]);
  const droppedBuf = useRef(0);

  const connect = useCallback(() => {
    if (!mounted.current) return;
    const ws = new WebSocket(WS_URL);
    wsRef.current = ws;

    ws.onopen = () => {
      if (!mounted.current) { ws.close(); return; }
      setConnected(true);
      retryDelay.current = 1000;
    };

    ws.onmessage = (ev) => {
      if (!mounted.current) return;
      try {
        const msg = JSON.parse(ev.data as string) as SpansMessage | MemMessage | SysMessage | { type: string };
        if      (msg.type === 'spans') {
          const batch = msg as SpansMessage;
          spanBuf.current.push(...batch.events);
          droppedBuf.current += batch.dropped ?? 0;
        }
        else if (msg.type === 'mem')  memBuf.current.push(msg as MemMessage);
        else if (msg.type === 'sys')  sysBuf.current.push(msg as SysMessage);
      } catch { /* ignore malformed */ }
    };

    ws.onclose = () => {
      if (!mounted.current) return;
      setConnected(false);
      wsRef.current = null;
      retryTimer.current = setTimeout(() => {
        retryDelay.current = Math.min(retryDelay.current * 2, 30000);
        connect();
      }, retryDelay.current);
    };

    ws.onerror = () => { ws.close(); };
  }, []);

  // Flush buffers → state at a fixed cadence (not on every message)
  useEffect(() => {
    const id = setInterval(() => {
      if (!mounted.current) return;
      if (spanBuf.current.length) {
        const batch = spanBuf.current.splice(0);
        setSpans(prev => {
          const next = [...prev, ...batch];
          return next.length > MAX_SPANS ? next.slice(-MAX_SPANS) : next;
        });
      }
      if (memBuf.current.length) {
        const batch = memBuf.current.splice(0);
        setMemSamples(prev => {
          const next = [...prev, ...batch];
          return next.length > MAX_SAMPLES ? next.slice(-MAX_SAMPLES) : next;
        });
      }
      if (droppedBuf.current) {
        const n = droppedBuf.current;
        droppedBuf.current = 0;
        setDroppedEvents(prev => prev + n);
      }
      if (sysBuf.current.length) {
        const batch = sysBuf.current.splice(0);
        setSysSamples(prev => {
          const next = [...prev, ...batch];
          return next.length > MAX_SAMPLES ? next.slice(-MAX_SAMPLES) : next;
        });
      }
    }, FLUSH_MS);
    return () => clearInterval(id);
  }, []);

  useEffect(() => {
    mounted.current = true;
    connect();
    return () => {
      mounted.current = false;
      if (retryTimer.current) clearTimeout(retryTimer.current);
      wsRef.current?.close();
    };
  }, [connect]);

  return { spans, memSamples, sysSamples, connected, droppedEvents };
}
