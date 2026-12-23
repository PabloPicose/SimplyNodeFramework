import React, { useMemo, useState } from 'react';
import { useProfilerSocket } from '../hooks/useProfilerSocket';
import { buildSpans } from '../spanUtils';
import type { CompleteSpan } from '../spanUtils';
import type { MarkMessage } from '../hooks/useProfilerSocket';
import { StatsPanel } from '../components/StatsPanel';
import { ThreadNames } from '../threads';
import { EventsPanel } from '../components/EventsPanel';
import { TraceTimeline } from '../components/TraceTimeline';
import { MemoryGraph } from '../components/MemoryGraph';
import { SysMonitor } from '../components/SysMonitor';
import { CallStackPanel } from '../components/CallStackPanel';

export const ProfilerDashboard: React.FC = () => {
  const [paused, setPaused] = useState(false);
  const {
    stats, resetStats, threadNames, marks, spans, memSamples, sysSamples, connected, droppedEvents,
  } = useProfilerSocket(paused);
  const [selectedMark, setSelectedMark] = useState<MarkMessage | null>(null);
  const [filter, setFilter] = useState('');
  const [showLogs, setShowLogs] = useState(true);
  const [selectedSpan, setSelectedSpan] = useState<CompleteSpan | null>(null);

  const completeSpans = useMemo(() => buildSpans(spans), [spans]);

  // The filter applies to the list and to the dots of both graphs.
  const visibleMarks = useMemo(() => {
    const needle = filter.trim().toLowerCase();
    return marks.filter(m =>
      (showLogs || m.kind === 'mark') &&
      (!needle || m.text.toLowerCase().includes(needle) || m.cat.toLowerCase().includes(needle)));
  }, [marks, filter, showLogs]);

  return (
    <ThreadNames.Provider value={threadNames}>
    <div style={{
      background: '#1a1a2e',
      minHeight: '100vh',
      padding: 16,
      color: '#e2e8f0',
      fontFamily: 'monospace',
    }}>
      {/* Header */}
      <div style={{ display: 'flex', alignItems: 'center', gap: 12, marginBottom: 16 }}>
        <h1 style={{ margin: 0, fontSize: 18, color: '#e2e8f0' }}>SNF Profiler</h1>
        <span style={{
          padding: '2px 10px',
          borderRadius: 12,
          fontSize: 12,
          background: connected ? '#064e3b' : '#7f1d1d',
          color:      connected ? '#34d399'  : '#fca5a5',
          border: `1px solid ${connected ? '#34d399' : '#f87171'}`,
        }}>
          {connected ? 'connected' : 'reconnecting…'}
        </span>
        <button
          onClick={() => setPaused(p => !p)}
          style={{
            padding: '2px 12px', borderRadius: 12, fontSize: 12, fontFamily: 'inherit', cursor: 'pointer',
            background: paused ? '#78350f' : '#1e293b',
            color:      paused ? '#fbbf24' : '#e2e8f0',
            border: `1px solid ${paused ? '#fbbf24' : '#334155'}`,
          }}
        >
          {paused ? 'Resume' : 'Pause'}
        </button>
        {droppedEvents > 0 && (
          <span title="Events lost because a thread's ring buffer was full"
                style={{ fontSize: 12, color: '#fbbf24' }}>
            {droppedEvents.toLocaleString()} events dropped
          </span>
        )}
      </div>

      {/* Main layout: scrollable content + sticky side panel */}
      <div style={{ display: 'flex', gap: 16, alignItems: 'flex-start' }}>
        <div style={{ flex: 1, minWidth: 0 }}>

          {/* Trace Timeline */}
          <section style={{ marginBottom: 20 }}>
            <h2 style={{ fontSize: 13, color: '#94a3b8', margin: '0 0 6px' }}>Trace Timeline</h2>
            <div style={{ background: '#0f172a', borderRadius: 6, padding: 8, overflowX: 'auto' }}>
              <TraceTimeline
                completeSpans={completeSpans}
                selectedSpan={selectedSpan}
                onSelectSpan={setSelectedSpan}
                marks={visibleMarks}
                selectedMark={selectedMark}
                onSelectMark={setSelectedMark}
              />
            </div>
          </section>

          {/* Statistics */}
          <section style={{ marginBottom: 20 }}>
            <h2 style={{ fontSize: 13, color: '#94a3b8', margin: '0 0 6px' }}>Statistics</h2>
            <div style={{ background: '#0f172a', borderRadius: 6, padding: 8 }}>
              <StatsPanel stats={stats} onReset={resetStats} />
            </div>
          </section>

          {/* Marks and logs */}
          <section style={{ marginBottom: 20 }}>
            <h2 style={{ fontSize: 13, color: '#94a3b8', margin: '0 0 6px' }}>Events</h2>
            <div style={{ background: '#0f172a', borderRadius: 6, padding: 8 }}>
              <EventsPanel
                marks={visibleMarks}
                total={marks.length}
                filter={filter}
                onFilter={setFilter}
                showLogs={showLogs}
                onShowLogs={setShowLogs}
                selected={selectedMark}
                onSelect={setSelectedMark}
              />
            </div>
          </section>

          {/* Memory + Sys side by side */}
          <div style={{ display: 'flex', gap: 16, flexWrap: 'wrap' }}>
            <section style={{ flex: '1 1 460px' }}>
              <h2 style={{ fontSize: 13, color: '#94a3b8', margin: '0 0 6px' }}>Memory</h2>
              <div style={{ background: '#0f172a', borderRadius: 6, padding: 8 }}>
                <MemoryGraph
                  samples={memSamples}
                  marks={visibleMarks}
                  selectedMark={selectedMark}
                  onSelectMark={setSelectedMark}
                />
              </div>
            </section>

            <section style={{ flex: '1 1 360px' }}>
              <h2 style={{ fontSize: 13, color: '#94a3b8', margin: '0 0 6px' }}>System</h2>
              <div style={{ background: '#0f172a', borderRadius: 6, padding: 8 }}>
                <SysMonitor samples={sysSamples} />
              </div>
            </section>
          </div>
        </div>

        {/* Call Stack side panel — slides in when a span is selected */}
        {selectedSpan && (
          <div style={{ position: 'sticky', top: 16 }}>
            <h2 style={{ fontSize: 13, color: '#94a3b8', margin: '0 0 6px' }}>Inspector</h2>
            <CallStackPanel
              selected={selectedSpan}
              allSpans={completeSpans}
              onClose={() => setSelectedSpan(null)}
            />
          </div>
        )}
      </div>
    </div>
    </ThreadNames.Provider>
  );
};

export default ProfilerDashboard;
