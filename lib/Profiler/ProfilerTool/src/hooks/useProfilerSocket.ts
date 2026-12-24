import { useState, useEffect, useRef, useCallback } from 'react';
import { SpanStats } from '../spanStats.ts';
import type { SpanStat } from '../spanStats.ts';
import { toPoint } from '../counters.ts';
import type { Counters, CountersMessage } from '../counters.ts';

// One trace event. Events arrive in batches: {"type":"spans","events":[...]}.
// Every "ts" in the stream is in nanoseconds.
export interface SpanMessage {
  ts: number;
  tid: number;
  cat: string;
  name: string;
  ph: 'B' | 'E' | 'I' | 'Q';  // Q follows the B of a task
  d?: number;      // spans open around this one, BEGIN and END only
  cpu?: number;    // CPU time used so far by the thread, BEGIN and END only; older recordings do not have it
  ns?: number;     // time in the queue, Q only
  bytes?: number;  // allocation size, ALLOC events only
}

interface SpansMessage {
  type: 'spans';
  dropped: number;  // events lost on the server since the previous message
  first: number;    // position of the first one among all the events of the run
  events: SpanMessage[];
}

export interface MemMessage {
  type: 'mem';
  ts: number;
  live: number;
  bytes: number;
  peak: number;
  high?: number;  // the most since the previous sample; older recordings do not have it
}

export interface SysMessage {
  type: 'sys';
  ts: number;
  cpu: number[];
  ram_used: number;
  ram_free: number;
  net: Record<string, { rx_Bps: number; tx_Bps: number }>;
  proc?: { cpu: number; ram: number };  // the application alone, 1 is a whole core; older recordings do not have it
  threads?: Record<string, number>;  // CPU of each thread, 1 is a whole core; older recordings do not have it
}

// Something that happened at one instant: TRACE_MARK or a log message.
export interface MarkMessage {
  seq: number;     // 1, 2, 3... in each run of the application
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
  events: MarkMessage[];
}

interface HelloMessage {
  type: 'hello';
  session: number;  // different in each run of the application
  dashboard?: string;  // different in each version of this page
  recording?: boolean;  // SNF_PROFILER_RECORD was used
}

interface ThreadsMessage {
  type: 'threads';
  names: Record<string, string>;
  about?: Record<string, string[]>;
}

export interface UseProfilerSocketResult {
  stats: SpanStat[];
  resetStats: () => void;
  clearMarks: () => void;
  threadNames: Record<string, string>;
  threadAbout: Record<string, string[]>;
  marks: MarkMessage[];
  spans: SpanMessage[];
  memSamples: MemMessage[];
  sysSamples: SysMessage[];
  counters: Counters;
  connected: boolean;
  recordingToDisk: boolean;
  droppedEvents: number;  // total events lost on the server (ring buffer full)
}

const MAX_SPANS   = 40000;
const MAX_MEM     = 36000;  // 1 hour
const MAX_SYS     = 7200;  // 1 hour
const MAX_POINTS  = 36000;  // of each counter
const MAX_MARKS   = 1000;
// Same host and port that served the page (with `npm run dev`, Vite proxies /ws).
const WS_URL      = `${window.location.protocol === 'https:' ? 'wss' : 'ws'}://${window.location.host}/ws`;
// A page opened from disk only shows recordings.
export const HAS_SERVER = window.location.protocol !== 'file:';
const STATS_MS    = 500;   // the table is easier to read if it changes less often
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
  const [counters,   setCounters]   = useState<Counters>({});
  const [connected,  setConnected]  = useState(false);
  const [recordingToDisk, setRecordingToDisk] = useState(false);
  const [stats,      setStats]      = useState<SpanStat[]>([]);
  const [threadNames, setThreadNames] = useState<Record<string, string>>({});
  const [threadAbout, setThreadAbout] = useState<Record<string, string[]>>({});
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
  const counterBuf = useRef<Counters>({});
  const counterTs = useRef<Record<string, number>>({});  // of the last point of each
  const lastSeq = useRef(0);
  const nextEvent = useRef(0);
  const lastMemTs = useRef(0);
  const session = useRef(0);
  const version = useRef<string | undefined>(undefined);
  const sessionChanged = useRef(false);
  const statsRef = useRef(new SpanStats());
  const namesBuf = useRef<Record<string, string> | null>(null);
  const aboutBuf = useRef<Record<string, string[]> | null>(null);
  const lastStats = useRef(0);
  const droppedBuf = useRef(0);

  const connect = useCallback(() => {
    if (!mounted.current) return;
    const addMemory = (samples: MemMessage[]) => {
      for (const s of samples) {
        if (s.ts <= lastMemTs.current) continue;  // known already
        lastMemTs.current = s.ts;
        memBuf.current.push(s);
      }
      trim(memBuf.current, MAX_MEM);
    };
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
        const msg = JSON.parse(ev.data as string) as HelloMessage | ThreadsMessage | SpansMessage | MarksMessage | MemMessage | SysMessage | { type: string };
        if (msg.type === 'hello') {
          const hello = msg as HelloMessage;
          if (version.current && version.current !== hello.dashboard) {
            // The application was updated: this page may not understand what it sends.
            window.location.reload();
            return;
          }
          version.current = hello.dashboard;
          setRecordingToDisk(hello.recording ?? false);
          if (session.current !== 0 && session.current !== hello.session) {
            // The application was restarted: its events do not mix with the old ones.
            for (const buffer of [spanBuf, markBuf, memBuf, sysBuf]) buffer.current.length = 0;
            counterBuf.current = {};
            counterTs.current = {};
            droppedBuf.current = 0;
            lastSeq.current = 0;
            nextEvent.current = 0;
            lastMemTs.current = 0;
            namesBuf.current = null;
            aboutBuf.current = null;
            statsRef.current = new SpanStats();
            sessionChanged.current = true;
          }
          session.current = hello.session;
        }
        else if (msg.type === 'threads') {
          namesBuf.current = { ...namesBuf.current, ...(msg as ThreadsMessage).names };
          aboutBuf.current = { ...aboutBuf.current, ...(msg as ThreadsMessage).about };
        }
        else if (msg.type === 'spans') {
          const batch = msg as SpansMessage;
          // On connecting come the last ones, which may be known already.
          const events = batch.events.slice(Math.max(0, nextEvent.current - batch.first));
          nextEvent.current = Math.max(nextEvent.current, batch.first + batch.events.length);
          statsRef.current.feed(events);
          spanBuf.current.push(...events);
          trim(spanBuf.current, MAX_SPANS);
          droppedBuf.current += batch.dropped ?? 0;
        }
        else if (msg.type === 'marks') {
          const batch = msg as MarksMessage;
          // The marks sent on connecting may arrive again, or be known already.
          for (const m of batch.events) {
            if (m.seq <= lastSeq.current) continue;
            lastSeq.current = m.seq;
            markBuf.current.push(m);
          }
          trim(markBuf.current, MAX_MARKS);
          droppedBuf.current += batch.dropped ?? 0;
        }
        else if (msg.type === 'counters') {
          for (const m of (msg as CountersMessage).points) {
            if (m.ts <= (counterTs.current[m.name] ?? 0)) continue;  // known already
            counterTs.current[m.name] = m.ts;
            trim(counterBuf.current[m.name] ??= [], MAX_POINTS - 1);
            counterBuf.current[m.name].push(toPoint(m));
          }
        }
        else if (msg.type === 'memhist') {
          // What happened before connecting, or while disconnected.
          addMemory((msg as unknown as { samples: MemMessage[] }).samples);
        }
        else if (msg.type === 'mem') {
          addMemory([msg as MemMessage]);
        }
        else if (msg.type === 'sys') {
          sysBuf.current.push(msg as SysMessage);
          trim(sysBuf.current, MAX_SYS);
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
      if (sessionChanged.current) {
        sessionChanged.current = false;
        setSpans([]);
        setMarks([]);
        setMemSamples([]);
        setSysSamples([]);
        setCounters({});
        setThreadNames({});
        setThreadAbout({});
        setDroppedEvents(0);
        lastStats.current = 0;
      }
      if (namesBuf.current) {
        const names = namesBuf.current;
        namesBuf.current = null;
        setThreadNames(prev => ({ ...prev, ...names }));
      }
      if (aboutBuf.current) {
        const about = aboutBuf.current;
        aboutBuf.current = null;
        setThreadAbout(prev => ({ ...prev, ...about }));
      }
      const now = Date.now();
      if (now - lastStats.current >= STATS_MS) {
        lastStats.current = now;
        setStats(statsRef.current.snapshot());
      }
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
          return next.length > MAX_MEM ? next.slice(-MAX_MEM) : next;
        });
      }
      if (Object.keys(counterBuf.current).length) {
        const batch = counterBuf.current;
        counterBuf.current = {};
        setCounters(prev => {
          const next = { ...prev };
          for (const [name, points] of Object.entries(batch)) next[name] = [...(prev[name] ?? []), ...points].slice(-MAX_POINTS);
          return next;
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
          return next.length > MAX_SYS ? next.slice(-MAX_SYS) : next;
        });
      }
    }, FLUSH_MS);
    return () => clearInterval(id);
  }, [paused]);

  useEffect(() => {
    mounted.current = true;
    if (HAS_SERVER) connect();
    return () => {
      mounted.current = false;
      if (retryTimer.current) clearTimeout(retryTimer.current);
      wsRef.current?.close();
    };
  }, [connect]);

  const resetStats = useCallback(() => {
    statsRef.current.reset();
    setStats([]);
  }, []);

  const clearMarks = useCallback(() => {
    markBuf.current.length = 0;
    setMarks([]);
  }, []);

  return { stats, resetStats, clearMarks, threadNames, threadAbout, marks, spans, memSamples, sysSamples, counters, connected, recordingToDisk, droppedEvents };
}
