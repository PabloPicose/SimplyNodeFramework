import React, { useEffect, useMemo, useRef, useState } from 'react';
import { fromFile, listServerRecordings, loadRecording } from '../recording';
import type { LoadProgress, Recording, RecordingSource } from '../recording';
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

// "trace-20261223T221500123Z-1.json.gz" → local time at which it starts
function startOf(name: string): string {
  const m = /-(\d{4})(\d\d)(\d\d)T(\d\d)(\d\d)(\d\d)(\d{3})Z-\d+\.[^.]+(\.gz)?$/.exec(name);
  if (!m) return '';
  const [y, mo, d, h, mi, s, ms] = m.slice(1, 8).map(Number);
  return new Date(Date.UTC(y, mo - 1, d, h, mi, s, ms)).toLocaleString();
}

// Chooses what to open: recordings of the application, or files dropped or picked.
export const RecordingPicker: React.FC<Props> = ({ hasServer, onLoaded }) => {
  const [available, setAvailable] = useState<RecordingSource[] | null>(null);
  const [chosen, setChosen] = useState<Set<string>>(new Set());
  const [progress, setProgress] = useState<LoadProgress | null>(null);
  const [error, setError] = useState('');
  const [dragging, setDragging] = useState(false);
  const abort = useRef<AbortController | null>(null);

  useEffect(() => {
    if (!hasServer) return;
    let current = true;
    listServerRecordings().then(files => {
      if (!current) return;
      setAvailable(files);
      setChosen(new Set(files.map(f => f.name)));
    }).catch(() => { if (current) setAvailable([]); });
    return () => { current = false; };
  }, [hasServer]);

  useEffect(() => () => abort.current?.abort(), []);

  const selected = useMemo(() => (available ?? []).filter(f => chosen.has(f.name)), [available, chosen]);

  const load = async (sources: RecordingSource[]) => {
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
      }, abort.current.signal));
    } catch (e) {
      if ((e as Error).name !== 'AbortError') setError((e as Error).message);
    } finally {
      setProgress(null);
    }
  };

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
                    <span style={{ color: '#e2e8f0', width: 170 }}>{startOf(f.name) || '—'}</span>
                    <span style={{ color: '#94a3b8', width: 70, textAlign: 'right' }}>{fmtSize(f.size)}</span>
                    <span style={{ color: '#64748b' }}>{f.name}</span>
                  </label>
                ))}
              </div>
            </>
          )}
        </>
      )}
    </div>
  );
};
