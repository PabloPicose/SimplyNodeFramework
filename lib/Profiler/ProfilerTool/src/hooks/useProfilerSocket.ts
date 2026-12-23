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

// Something that happened at one instant: TRACE_MARK or a log message.
export interface MarkMessage {
  id: number;      // assigned here, unique per page
  kind: 'mark' | 'log';
  level?: string;  // logs only
  ts: number;
  wall: number;    // ms since the epoch
  tid: number;
  cat: string;     // logs: file:line
  text: string;
}

interface MarksMessage {
  type: 'marks';
  dropped: number;
  events: Omit<MarkMessage, 'id'>[];
}

export interface UseProfilerSocketResult {
  marks: MarkMessage[];
  spans: SpanMessage[];
  memSamples: MemMessage[];
  sysSamples: SysMessage[];
  connected: boolean;
  droppedEvents: number;  // total events lost on the server (ring buffer full)
}

const MAX_SPANS   = 8000;
const MAX_SAMPLES = 300;
const MAX_MARKS   = 1000;
// Same host and port that served the page (with `npm run dev`, Vite proxies /ws).
const WS_URL      = `${window.location.protocol === 'https:' ? 'wss' : 'ws'}://${window.location.host}/ws`;
const FLUSH_MS    = 100;   // batch messages → max 10 React re-renders/sec

// Keeps only the newest `max` elements, in place.
function trim<T>(buffer: T[], max: number) {
  if (buffer.length > max) buffer.splice(0, buffer.length - max);
}

// While `paused` the returned data does not change. What arrives meanwhile is
// kept (up to the same limits) and shown when resuming.
export function useProfilerSocket(paused: boolean): UseProfilerSocketResult {
  const [marks,      setMarks]      = useState<MarkMessage[]>([]);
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
  const markBuf = useRef<MarkMessage[]>([]);
  const nextMarkId = useRef(1);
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
        const msg = JSON.parse(ev.data as string) as SpansMessage | MarksMessage | MemMessage | SysMessage | { type: string };
        if      (msg.type === 'spans') {
          const batch = msg as SpansMessage;
          spanBuf.current.push(...batch.events);
          trim(spanBuf.current, MAX_SPANS);
          droppedBuf.current += batch.dropped ?? 0;
        }
        else if (msg.type === 'marks') {
          const batch = msg as MarksMessage;
          for (const m of batch.events) markBuf.current.push({ ...m, id: nextMarkId.current++ });
          trim(markBuf.current, MAX_MARKS);
          droppedBuf.current += batch.dropped ?? 0;
        }
        else if (msg.type === 'mem') {
          memBuf.current.push(msg as MemMessage);
          trim(memBuf.current, MAX_SAMPLES);
        }
        else if (msg.type === 'sys') {
          sysBuf.current.push(msg as SysMessage);
          trim(sysBuf.current, MAX_SAMPLES);
        }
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
    if (paused) return;
    const id = setInterval(() => {
      if (!mounted.current) return;
      if (spanBuf.current.length) {
        const batch = spanBuf.current.splice(0);
        setSpans(prev => {
          const next = [...prev, ...batch];
          return next.length > MAX_SPANS ? next.slice(-MAX_SPANS) : next;
        });
      }
      if (markBuf.current.length) {
        const batch = markBuf.current.splice(0);
        setMarks(prev => {
          const next = [...prev, ...batch];
          return next.length > MAX_MARKS ? next.slice(-MAX_MARKS) : next;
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
  }, [paused]);

  useEffect(() => {
    mounted.current = true;
    connect();
    return () => {
      mounted.current = false;
      if (retryTimer.current) clearTimeout(retryTimer.current);
      wsRef.current?.close();
    };
  }, [connect]);

  return { marks, spans, memSamples, sysSamples, connected, droppedEvents };
}
