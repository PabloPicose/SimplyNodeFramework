// What each part of the page shows, for the "?" next to its title.
export const HELP = {
  timeline: 'What each thread was doing, and when.\n\nUnder the name of each thread is the CPU it used in the time shown: 100% is one whole core. Put the mouse over the name to know what the thread is for.\n\nEach bar is one run of a piece of code measured with TRACE_EVENT. The wider, the longer it took. A bar under another one ran inside it.\n\nClick a bar for its details, and to see when it ran in Memory. The line under the mouse is the same moment in Memory; click an empty place to leave a mark there. The vertical lines are the entries of Events.\n\nDrag to move, Ctrl + wheel to zoom. Moving pauses the page; Resume goes back to live.',
  statistics: 'All the runs of each TRACE_EVENT together, to find what takes the most time.\n\nClick a row to go to its slowest call, or a column title to sort by it. Put the mouse over any number to know what it means.',
  events: 'Things that happened at one moment, newest first: the texts of TRACE_MARK and the messages of the Logger.\n\nThe name in colour is the category, the first argument of TRACE_MARK("Orders", text): use any name. For the logs, it is the level.\n\nClick one to go to that moment in the graphs.',
  memory: 'Memory taken with "new" by the application and not returned yet. Memory taken with malloc() is not counted.\n\nThe dots are the entries of Events: click one to see that moment in the timeline.\n\nDrag to move, Ctrl + wheel to zoom. The blue band is what the timeline shows. The line under the mouse is the same moment in the timeline; click to leave a mark there.',
  system: 'The whole computer, not only this application. Live, it shows the last minute.',
  recording: 'Everything that was recorded: memory above, Events below.\n\nThe blue part is what you see in the graphs under it. Click or drag to move it, and use the buttons to make it wider or narrower.',
  inspector: 'The bar you clicked in the timeline.',
};
