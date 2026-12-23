import React, { useMemo, useState } from 'react';
import type { MarkMessage } from '../hooks/useProfilerSocket';
import type { MarkGroup } from '../markUtils';
import { groupName, markColor, markGroups, wallTime } from '../markUtils';
import { Button } from './Section';
import { useThreadLabel } from '../threads';

interface Props {
  marks: MarkMessage[];     // already filtered
  all: MarkMessage[];
  filter: string;
  onFilter: (text: string) => void;
  group: MarkGroup;
  onGroup: (group: MarkGroup) => void;
  onClear?: () => void;   // live only
  selected: MarkMessage | null;
  onSelect: (m: MarkMessage | null) => void;
}

const ROWS_STEP = 200;

// Chooses one category of TRACE_MARK, one level of the logs, or all of them.
const GroupSelect: React.FC<{ all: MarkMessage[]; group: MarkGroup; onGroup: (group: MarkGroup) => void }> = ({
  all, group, onGroup,
}) => {
  const groups = useMemo(() => {
    const found = markGroups(all);
    // The chosen one stays in the list, also when there are no events of it.
    const { kind, name } = group;
    if (kind && name !== undefined && !found[kind].some(([n]) => n === name)) found[kind].push([name, 0]);
    return found;
  }, [all, group]);
  const option = (kind: MarkMessage['kind'], name: string, count: number) => (
    <option key={name} value={JSON.stringify({ kind, name })}>{name || '(no category)'} ({count})</option>
  );
  return (
    <select
      aria-label="Category" data-tip="Show only one category, here and in the graphs"
      value={JSON.stringify(group)} onChange={e => onGroup(JSON.parse(e.target.value) as MarkGroup)}
      style={{ background: '#1e293b', color: '#e2e8f0', border: '1px solid #334155', borderRadius: 4, font: 'inherit', padding: '4px 6px', maxWidth: 240 }}
    >
      <option value="{}">All categories</option>
      {(groups.mark.length > 0 || group.kind === 'mark') && (
        <optgroup label="Marks">
          <option value={JSON.stringify({ kind: 'mark' })}>All marks, no logs</option>
          {groups.mark.map(([name, count]) => option('mark', name, count))}
        </optgroup>
      )}
      {(groups.log.length > 0 || group.kind === 'log') && (
        <optgroup label="Logs">
          <option value={JSON.stringify({ kind: 'log' })}>All logs</option>
          {groups.log.map(([name, count]) => option('log', name, count))}
        </optgroup>
      )}
    </select>
  );
};

// TRACE_MARK events and log messages, newest first.
export const EventsPanel: React.FC<Props> = ({
  marks, all, filter, onFilter, group, onGroup, onClear, selected, onSelect,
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
          placeholder="Filter by text"
          aria-label="Filter events"
          style={{
            flex: '0 1 280px', background: '#1e293b', color: '#e2e8f0',
            border: '1px solid #334155', borderRadius: 4, padding: '4px 8px', font: 'inherit',
          }}
        />
        <GroupSelect all={all} group={group} onGroup={onGroup} />
        <span data-tip={`Shown with this filter, of all those kept${onClear ? '. The page keeps the last 1,000' : ''}`}>
          {marks.length} of {all.length}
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
            <span data-tip={m.kind === 'mark'
              ? `${m.cat}: the category given in TRACE_MARK("category", text)` : 'A message of the Logger, with its level'}
              style={{ color: markColor(m), flexShrink: 0, width: 100, overflow: 'hidden', textOverflow: 'ellipsis', whiteSpace: 'nowrap' }}>
              {groupName(m)}
            </span>
            <span data-tip="Thread in which it happened" style={{ color: '#64748b', flexShrink: 0 }}>{threadLabel(m.tid)}</span>
            {m.kind === 'log' && (
              <span data-tip="File and line that wrote the message" style={{ color: '#94a3b8', flexShrink: 0 }}>{m.cat}</span>
            )}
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
