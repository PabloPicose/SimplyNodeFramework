import React, { useEffect, useMemo, useRef, useState } from 'react';
import { filesOf, fromFile, listServerRecordings, loadRecording, startOf } from '../recording';
import type { LoadProgress, Recording, RecordingSource, ServerRecordings, TimeRange } from '../recording';
import { Button } from './Section';

interface Props {
  hasServer: boolean;   // false when the page was opened from disk
  onLoaded: (r: Recording) => void;
}

function fmtSize(n: number): string {
  if (n >= 1e9) return `${(n / 1e9).toFixed(1)} GB`;
  if (n >= 1e6) return `${(n / 1e6).toFixed(1)} MB`;
  return `${Math.ceil(n / 1e3)} KB`;
}

// The value of an <input type="datetime-local"> is local time without zone.
function toInput(ms: number): string {
  const d = new Date(ms);
  return new Date(ms - d.getTimezoneOffset() * 60_000).toISOString().slice(0, 19);
}

const INPUT: React.CSSProperties = {
  background: '#1e293b', color: '#e2e8f0', border: '1px solid #334155', borderRadius: 4,
  padding: '2px 6px', fontFamily: 'inherit', fontSize: 12, colorScheme: 'dark',
};

// Chooses what to open: recordings of the application, or files dropped or picked.
export const RecordingPicker: React.FC<Props> = ({ hasServer, onLoaded }) => {
  const [server, setServer] = useState<ServerRecordings | null>(null);
  const available = server?.files ?? null;
  const [from, setFrom] = useState('');
  const [to, setTo] = useState('');
  const [chosen, setChosen] = useState<Set<string>>(new Set());
  const [progress, setProgress] = useState<LoadProgress | null>(null);
  const [error, setError] = useState('');
  const [dragging, setDragging] = useState(false);
  const abort = useRef<AbortController | null>(null);

  useEffect(() => {
    if (!hasServer) return;
    let current = true;
    listServerRecordings().then(found => {
      if (!current) return;
      setServer(found);
      setChosen(new Set(found.files.map(f => f.name)));
      setFrom(toInput(found.started));
      setTo(toInput(found.now + 1000));  // it has no milliseconds: do not leave out the last ones
    }).catch(() => { if (current) setServer({ started: 0, now: 0, files: [] }); });
    return () => { current = false; };
  }, [hasServer]);

  useEffect(() => () => abort.current?.abort(), []);

  const selected = useMemo(() => (available ?? []).filter(f => chosen.has(f.name)), [available, chosen]);

  const load = async (sources: RecordingSource[], range?: TimeRange) => {
    if (!sources.length) return;
    setError('');
    abort.current = new AbortController();
    let shown = 0;
    try {
      onLoaded(await loadRecording(sources, p => {
        const now = performance.now();
        if (now - shown < 100) return;
        shown = now;
        setProgress(p);
      }, abort.current.signal, range));
    } catch (e) {
      if ((e as Error).name !== 'AbortError') setError((e as Error).message);
    } finally {
      setProgress(null);
    }
  };

  // The list may be old: what is being recorded has grown since.
  const loadTime = async (rangeOf: (now: ServerRecordings) => TimeRange) => {
    try {
      const found = await listServerRecordings();
      const range = rangeOf(found);
      const files = filesOf(found.files, range);
      if (files.length) await load(files, range);
      else setError('Nothing was recorded in that time');
    } catch (e) {
      setError((e as Error).message);
    }
  };
  const sizeOf = (range: TimeRange) =>
    fmtSize(filesOf(available ?? [], range).reduce((n, f) => n + f.size, 0));
  const typed = { from: new Date(from).getTime(), to: new Date(to).getTime() };
  const validTime = typed.from < typed.to;  // false also if one is not a date

  const toggle = (name: string) => setChosen(prev => {
    const next = new Set(prev);
    if (!next.delete(name)) next.add(name);
    return next;
  });

  return (
    <div
      onDragOver={e => { e.preventDefault(); setDragging(true); }}
      onDragLeave={() => setDragging(false)}
      onDrop={e => {
        e.preventDefault();
        setDragging(false);
        void load([...e.dataTransfer.files].map(fromFile));
      }}
      style={{
        border: `1px dashed ${dragging ? '#38bdf8' : '#334155'}`, borderRadius: 6, padding: 16,
        marginBottom: 20, background: '#0f172a', textAlign: 'left', fontSize: 12,
      }}
    >
      {progress ? (
        <div style={{ display: 'flex', gap: 12, alignItems: 'center' }}>
          <progress value={progress.doneBytes} max={progress.totalBytes} style={{ flex: 1 }} />
          <span>{fmtSize(progress.doneBytes)} of {fmtSize(progress.totalBytes)}</span>
          <Button onClick={() => abort.current?.abort()}>Cancel</Button>
        </div>
      ) : (
        <>
          <div style={{ display: 'flex', gap: 12, alignItems: 'center', flexWrap: 'wrap' }}>
            <label style={{ cursor: 'pointer', color: '#38bdf8' }}>
              Open files…
              <input type="file" multiple style={{ display: 'none' }}
                onChange={e => { void load([...(e.target.files ?? [])].map(fromFile)); e.target.value = ''; }} />
            </label>
            <span style={{ color: '#64748b' }}>or drop them here: all the blocks of a recording at once</span>
          </div>
          {error && <div role="alert" style={{ color: '#fca5a5', marginTop: 8 }}>{error}</div>}

          {hasServer && available !== null && available.length === 0 && (
            <div style={{ color: '#64748b', marginTop: 12 }}>
              This application is not recording: use SNF_PROFILER_RECORD.
            </div>
          )}
          {available !== null && available.length > 0 && (
            <>
              <div style={{ margin: '16px 0 6px', color: '#e2e8f0' }}>What time do you want to see?</div>
              <div style={{ display: 'flex', gap: 8, alignItems: 'center', flexWrap: 'wrap' }}>
                <Button data-tip="From the moment the application started until now"
                  onClick={() => void loadTime(s => ({ from: s.started, to: s.now }))}>
                  Since it started ({sizeOf({ from: server!.started, to: Infinity })})
                </Button>
                {([['Last minute', 60], ['Last 10 minutes', 600], ['Last hour', 3600]] as const).map(([label, seconds]) => (
                  <Button key={label} data-tip="Until now, also of earlier runs of the application"
                    onClick={() => void loadTime(s => ({ from: s.now - seconds * 1000, to: s.now }))}>{label}</Button>
                ))}
              </div>
              <div style={{ display: 'flex', gap: 8, alignItems: 'center', flexWrap: 'wrap', marginTop: 8 }}>
                <label>from <input type="datetime-local" step={1} value={from} style={INPUT} onChange={e => setFrom(e.target.value)} /></label>
                <label>to <input type="datetime-local" step={1} value={to} style={INPUT} onChange={e => setTo(e.target.value)} /></label>
                <Button disabled={!validTime} onClick={() => void loadTime(() => typed)}>
                  Load this time{validTime ? ` (${sizeOf(typed)})` : ''}
                </Button>
              </div>
              <details style={{ marginTop: 14 }}>
              <summary style={{ cursor: 'pointer', color: '#94a3b8' }}>Or choose whole files, also of earlier runs</summary>
              <div style={{ display: 'flex', gap: 12, alignItems: 'center', margin: '12px 0 6px' }}>
                <Button onClick={() => void load(selected)} disabled={!selected.length}>
                  Load {selected.length} of {available.length} ({fmtSize(selected.reduce((n, f) => n + f.size, 0))})
                </Button>
                <Button onClick={() => setChosen(new Set(available.map(f => f.name)))}>All</Button>
                <Button onClick={() => setChosen(new Set())}>None</Button>
              </div>
              <div style={{ maxHeight: 220, overflowY: 'auto' }}>
                {[...available].reverse().map(f => (
                  <label key={f.name} style={{ display: 'flex', gap: 10, padding: '2px 4px', cursor: 'pointer' }}>
                    <input type="checkbox" checked={chosen.has(f.name)} onChange={() => toggle(f.name)} />
                    <span style={{ color: '#e2e8f0', width: 170 }}>{startOf(f.name) === null ? '—' : new Date(startOf(f.name)!).toLocaleString()}</span>
                    <span style={{ color: '#94a3b8', width: 70, textAlign: 'right' }}>{fmtSize(f.size)}</span>
                    <span style={{ color: '#64748b' }}>{f.name}</span>
                  </label>
                ))}
              </div>
              </details>
            </>
          )}
        </>
      )}
    </div>
  );
};
