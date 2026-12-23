import React, { useMemo, useState } from 'react';
import { HAS_SERVER, useProfilerSocket } from '../hooks/useProfilerSocket';
import { HELP } from '../help';
import { Help, Tooltips } from '../components/Tooltips';
import { filterMarks } from '../markUtils';
import type { Recording } from '../recording';
import { RecordingView } from './RecordingView';
import { RecordingPicker } from '../components/RecordingPicker';
import { Button, Section } from '../components/Section';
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

  // One minute: one sample every 500 ms.
  const recentSys = useMemo(() => sysSamples.slice(-120), [sysSamples]);

  // The timeline shows the last seconds: with more, the bars are too thin to see.
  const [seconds, setSeconds] = useState(5);
  const recentSpans = useMemo(() => {
    const end = completeSpans.reduce((m, s) => Math.max(m, s.endNs), 0);
    return completeSpans.filter(s => s.endNs >= end - seconds * 1e9);
  }, [completeSpans, seconds]);

  // The filter applies to the list and to the dots of both graphs.
  const visibleMarks = useMemo(() => filterMarks(marks, filter, showLogs), [marks, filter, showLogs]);

  // Recordings: null while watching live.
  const [recording, setRecording] = useState<Recording | null>(null);
  const [recordingId, setRecordingId] = useState(0);  // a new one starts with a new view
  const [picking, setPicking] = useState(!HAS_SERVER);

  return (
    <ThreadNames.Provider value={threadNames}>
    <Tooltips />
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
        {recording === null && HAS_SERVER && (
          <>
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
            <Button active={paused} data-tip={paused
              ? 'Go on showing what the application does, including the last part of what you missed'
              : 'Freeze this page to look at it calmly. The application does not stop: it keeps running and sending data'} onClick={() => setPaused(p => !p)}>{paused ? 'Resume' : 'Pause'}</Button>
          </>
        )}
        <Button active={picking} data-tip="Open what was recorded on disk with SNF_PROFILER_RECORD, also by earlier runs" onClick={() => setPicking(p => !p)}>Recordings</Button>
        {recording !== null && HAS_SERVER && (
          <Button onClick={() => { setRecording(null); setPicking(false); }}>Back to live</Button>
        )}
        {recording === null && droppedEvents > 0 && (
          <span data-tip="Measurements lost because a thread made them faster than they could be sent"
                style={{ fontSize: 12, color: '#fbbf24' }}>
            {droppedEvents.toLocaleString()} events dropped
          </span>
        )}
      </div>

      {picking && (
        <RecordingPicker hasServer={HAS_SERVER} onLoaded={r => {
          setRecording(r);
          setRecordingId(id => id + 1);
          setPicking(false);
        }} />
      )}
      {recording !== null && <RecordingView key={recordingId} recording={recording} />}

      {recording === null && HAS_SERVER && (
      <div style={{ display: 'flex', gap: 16, alignItems: 'flex-start' }}>
        <div style={{ flex: 1, minWidth: 0 }}>

          {/* Trace Timeline */}
          <Section title="Trace Timeline" help={HELP.timeline} scrollX>
              <div style={{ display: 'flex', gap: 6, marginBottom: 8, fontSize: 12, color: '#94a3b8' }}
                data-tip="How much time to show. In a busy application the page keeps less than this">
                Last
                {[1, 5, 30, 300].map(n => (
                  <Button key={n} active={seconds === n} onClick={() => setSeconds(n)}>
                    {n < 60 ? `${n} s` : `${n / 60} min`}
                  </Button>
                ))}
              </div>
              <TraceTimeline
                completeSpans={recentSpans}
                selectedSpan={selectedSpan}
                onSelectSpan={setSelectedSpan}
                marks={visibleMarks}
                selectedMark={selectedMark}
                onSelectMark={setSelectedMark}
              />
          </Section>

          {/* Statistics */}
          <Section title="Statistics" help={HELP.statistics}>
              <StatsPanel stats={stats} onReset={resetStats} />
          </Section>

          {/* Marks and logs */}
          <Section title="Events" help={HELP.events}>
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
          </Section>

          {/* Memory + Sys side by side */}
          <div style={{ display: 'flex', gap: 16, flexWrap: 'wrap' }}>
            <Section title="Memory" help={HELP.memory} flex="1 1 460px">
                <MemoryGraph
                  samples={memSamples}
                  marks={visibleMarks}
                  selectedMark={selectedMark}
                  onSelectMark={setSelectedMark}
                />
          </Section>

            <Section title="System" help={HELP.system} flex="1 1 360px">
                <SysMonitor samples={recentSys} />
          </Section>
          </div>
        </div>

        {/* Call Stack side panel — slides in when a span is selected */}
        {selectedSpan && (
          <div style={{ position: 'sticky', top: 16 }}>
            <h2 style={{ fontSize: 13, color: '#94a3b8', margin: '0 0 6px' }}>Inspector<Help tip={HELP.inspector} /></h2>
            <CallStackPanel
              selected={selectedSpan}
              allSpans={completeSpans}
              onClose={() => setSelectedSpan(null)}
            />
          </div>
        )}
      </div>
      )}
    </div>
    </ThreadNames.Provider>
  );
};

export default ProfilerDashboard;
