import React, { useMemo, useState } from 'react';
import type { MarkMessage } from '../hooks/useProfilerSocket';
import { markColor, wallTime } from '../markUtils';
import { Button } from './Section';
import { useThreadLabel } from '../threads';

interface Props {
  marks: MarkMessage[];     // already filtered
  total: number;
  filter: string;
  onFilter: (text: string) => void;
  showLogs: boolean;
  onShowLogs: (show: boolean) => void;
  onClear?: () => void;   // live only
  selected: MarkMessage | null;
  onSelect: (m: MarkMessage | null) => void;
}

const ROWS_STEP = 200;

// TRACE_MARK events and log messages, newest first.
export const EventsPanel: React.FC<Props> = ({
  marks, total, filter, onFilter, showLogs, onShowLogs, onClear, selected, onSelect,
}) => {
  const threadLabel = useThreadLabel();
  const [limit, setLimit] = useState(ROWS_STEP);
  const rows = useMemo(() => marks.slice(-limit).reverse(), [marks, limit]);

  return (
    <div style={{ fontFamily: 'monospace', fontSize: 12, textAlign: 'left' }}>
      <div style={{ display: 'flex', gap: 12, alignItems: 'center', marginBottom: 8, color: '#94a3b8' }}>
        <input
          value={filter}
          onChange={e => onFilter(e.target.value)}
          placeholder="Filter by text or category"
          aria-label="Filter events"
          style={{
            flex: '0 1 280px', background: '#1e293b', color: '#e2e8f0',
            border: '1px solid #334155', borderRadius: 4, padding: '4px 8px', font: 'inherit',
          }}
        />
        <label data-tip="Show also the messages of the Logger, not only those of TRACE_MARK" style={{ cursor: 'pointer' }}>
          <input type="checkbox" checked={showLogs} onChange={e => onShowLogs(e.target.checked)} /> logs
        </label>
        <span data-tip={`Shown with this filter, of all those kept${onClear ? '. The page keeps the last 1,000' : ''}`}>
          {marks.length} of {total}
        </span>
        {onClear && <Button data-tip="Forget these and start with an empty list" onClick={onClear}>Clear</Button>}
      </div>

      <div style={{ height: 190, overflowY: 'auto' }}>
        {rows.length === 0 && <div style={{ padding: 8, color: '#888' }}>No events</div>}
        {rows.map(m => (
          <div
            key={m.seq}
            onClick={() => onSelect(m === selected ? null : m)}
            style={{
              display: 'flex', gap: 10, padding: '2px 6px', cursor: 'pointer', borderRadius: 3,
              background: m === selected ? '#172554' : 'transparent',
            }}
          >
            <span data-tip="When it happened" style={{ color: '#64748b', flexShrink: 0 }}>{wallTime(m)}</span>
            <span data-tip={m.kind === 'mark' ? 'Written with TRACE_MARK' : 'A message of the Logger, with its level'}
              style={{ color: markColor(m), flexShrink: 0, width: 64 }}>{m.level ?? 'MARK'}</span>
            <span data-tip="Thread in which it happened" style={{ color: '#64748b', flexShrink: 0 }}>{threadLabel(m.tid)}</span>
            <span data-tip={m.kind === 'mark' ? 'The category given in TRACE_MARK("category", text)' : 'File and line that wrote the message'}
              style={{ color: '#94a3b8', flexShrink: 0 }}>{m.cat}</span>
            <span style={{ color: '#e2e8f0', whiteSpace: 'pre-wrap', wordBreak: 'break-word' }}>{m.text}</span>
          </div>
        ))}
        {marks.length > limit && (
          <button onClick={() => setLimit(n => n + ROWS_STEP)} style={{
            background: 'none', border: 'none', color: '#38bdf8', font: 'inherit', cursor: 'pointer', padding: 6,
          }}>Show {ROWS_STEP} earlier</button>
        )}
      </div>
    </div>
  );
};
