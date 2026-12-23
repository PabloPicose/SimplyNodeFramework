// What each part of the page shows, for the "?" next to its title.
export const HELP = {
  timeline: 'What each thread was doing, and when.\n\nEach bar is one run of a piece of code measured with TRACE_EVENT. The wider, the longer it took. A bar under another one ran inside it.\n\nClick a bar for its details. The vertical lines are the entries of Events.',
  statistics: 'All the runs of each TRACE_EVENT together, to find what takes the most time.\n\nClick a column title to sort by it. Put the mouse over any number to know what it means.',
  events: 'Things that happened at one moment, newest first: the texts of TRACE_MARK and the messages of the Logger.\n\nClick one to see it in the graphs.',
  memory: 'Memory taken with "new" by the application and not returned yet. Memory taken with malloc() is not counted.\n\nThe dots are the entries of Events.',
  system: 'The whole computer, not only this application. Live, it shows the last minute.',
  recording: 'Everything that was recorded: memory above, Events below.\n\nThe blue part is what you see in the graphs under it. Click or drag to move it, and use the buttons to make it wider or narrower.',
  inspector: 'The bar you clicked in the timeline.',
};
