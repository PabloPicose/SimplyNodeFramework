import React, { useMemo, useState } from 'react';
import { HAS_SERVER, useProfilerSocket } from '../hooks/useProfilerSocket';
import { useTimeCursor } from '../hooks/useTimeCursor';
import { useLiveTime } from '../hooks/useTimeControl';
import { SlowestCalls } from '../components/SlowestCalls';
import { useSlowest } from '../hooks/useSlowest';
import { around, centered, clampWindow, moveAlong } from '../timeView';
import type { TimeControl, TimeWindow } from '../timeView';
import { AutomaticToggle, TimeControls } from '../components/TimeControls';
import { HELP } from '../help';
import { Help, Tooltips } from '../components/Tooltips';
import type { MarkGroup } from '../markUtils';
import { filterMarks } from '../markUtils';
import type { Recording } from '../recording';
import { RecordingView } from './RecordingView';
import { RecordingPicker } from '../components/RecordingPicker';
import { Button, Section } from '../components/Section';
import { buildSpans, slowestSpans } from '../spanUtils';
import type { CompleteSpan } from '../spanUtils';
import type { MarkMessage } from '../hooks/useProfilerSocket';
import { StatsPanel } from '../components/StatsPanel';
import { ThreadNames } from '../threads';
import { EventsPanel } from '../components/EventsPanel';
import { TraceTimeline } from '../components/TraceTimeline';
import { MemoryGraph } from '../components/MemoryGraph';
import { CountersGraph } from '../components/CountersGraph';
import { AppMonitor } from '../components/AppMonitor';
import { SysMonitor } from '../components/SysMonitor';
import { CallStackPanel } from '../components/CallStackPanel';

export const ProfilerDashboard: React.FC = () => {
  const [paused, setPaused] = useState(false);
  const {
    stats, resetStats, clearMarks, threadNames, threadAbout, marks, spans, memSamples, sysSamples, counters, connected, recordingToDisk, droppedEvents,
  } = useProfilerSocket(paused);
  const [selectedMark, setSelectedMark] = useState<MarkMessage | null>(null);
  const [filter, setFilter] = useState('');
  const [group, setGroup] = useState<MarkGroup>({});
  const [automatic, setAutomatic] = useState(true);
  const [selectedSpan, setSelectedSpan] = useState<CompleteSpan | null>(null);

  const completeSpans = useMemo(() => buildSpans(spans), [spans]);

  // All the time there is something to see of. The graphs show a part of it each.
  const limits = useMemo(() => {
    let from = Infinity, to = 0;
    for (const s of completeSpans) { from = Math.min(from, s.beginNs); to = Math.max(to, s.endNs); }
    for (const list of [marks, memSamples]) {
      if (!list.length) continue;
      from = Math.min(from, list[0].ts);
      to = Math.max(to, list[list.length - 1].ts);
    }
    return to > from ? { from, to } : { from: 0, to: 1 };
  }, [completeSpans, marks, memSamples]);
  const lastMinute = useMemo(() => sysSamples.slice(-120), [sysSamples]);
  const pause = () => setPaused(true);
  const timelineOwn = useLiveTime(5e9, limits, paused, pause);
  const memoryOwn = useLiveTime(30e9, limits, paused, pause);
  // Moving one graph moves the other.
  const link = (own: TimeControl, other: TimeControl) => ({
    ...own,
    setView: (w: TimeWindow) => {
      own.setView(w);
      other.setView(moveAlong(other.view, own.view, clampWindow(w, limits)));
    },
  });
  const timeline = link(timelineOwn, memoryOwn);
  const memoryTime = link(memoryOwn, timelineOwn);
  const togglePause = () => {
    if (paused) { timelineOwn.follow(); memoryOwn.follow(); }
    setPaused(!paused);
  };
  const goTo = (ts: number) => {
    timelineOwn.setView(centered(ts, timeline.view.to - timeline.view.from));
    // Without moving what is under the mouse, unless it is not there.
    const { from, to } = memoryOwn.view;
    if (ts < from || ts > to) memoryOwn.setView(centered(ts, to - from));
  };
  const cursor = useTimeCursor({ timeline: timeline.view, memory: memoryTime.view }, (ts, from) => {
    pause();
    if (from === 'memory' && (ts < timeline.view.from || ts > timeline.view.to)) goTo(ts);
  });
  const goToMark = (m: MarkMessage | null) => {
    setSelectedMark(m);
    if (m) goTo(m.ts);
  };

  const slowest = useSlowest(of => slowestSpans(completeSpans, of), s => {
    setSelectedSpan(s);
    timeline.setView(around(s));
  });

  // The filter applies to the list and to the dots of both graphs.
  const visibleMarks = useMemo(() => filterMarks(marks, filter, group), [marks, filter, group]);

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
              : 'Freeze this page to look at it calmly. The application does not stop: it keeps running and sending data'} onClick={togglePause}>{paused ? 'Resume' : 'Pause'}</Button>
          </>
        )}
        <Button active={picking} data-tip="Open what was recorded on disk with SNF_PROFILER_RECORD, also by earlier runs" onClick={() => setPicking(p => !p)}>
          {recordingToDisk ? 'Recordings: choose a time' : 'Recordings'}
        </Button>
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

          <Section title="Trace Timeline" help={HELP.timeline}>
            <SlowestCalls slowest={slowest} names={stats} />
            <TimeControls time={timeline} widths={[1e9, 5e9, 30e9]} cursor={cursor}>
              <AutomaticToggle on={automatic} onChange={setAutomatic} />
            </TimeControls>
            <TraceTimeline
              automatic={automatic} spans={completeSpans} about={threadAbout} sys={sysSamples} time={timeline} cursor={cursor} selectedSpan={selectedSpan} onSelectSpan={setSelectedSpan}
              marks={visibleMarks} selectedMark={selectedMark} onSelectMark={setSelectedMark}
            />
          </Section>

          <Section title="Memory" help={HELP.memory}>
            <MemoryGraph
              samples={memSamples} time={memoryTime} cursor={cursor} running={selectedSpan ? { from: selectedSpan.beginNs, to: selectedSpan.endNs } : undefined}
              other={timeline.view} marks={visibleMarks}
              selectedMark={selectedMark} onSelectMark={goToMark} onGoTo={goTo}
            />
          </Section>

          {Object.keys(counters).length > 0 && (
            <Section title="Counters" help={HELP.counters}>
              <CountersGraph counters={counters} time={memoryTime} cursor={cursor} />
            </Section>
          )}

          <Section title="Events" help={HELP.events}>
            <EventsPanel
              marks={visibleMarks} all={marks} filter={filter} onFilter={setFilter}
              group={group} onGroup={setGroup} onClear={clearMarks}
              selected={selectedMark} onSelect={goToMark}
            />
          </Section>

          <Section title="Statistics" help={HELP.statistics}>
            <StatsPanel stats={stats} onReset={resetStats} onPick={slowest.start} />
          </Section>

          <Section title="Application" help={HELP.application}>
            <AppMonitor samples={lastMinute} />
          </Section>

          <Section title="System" help={HELP.system}>
            <SysMonitor samples={lastMinute} />
          </Section>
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
