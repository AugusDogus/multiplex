/** Where playback can go, in seconds of the media element's own clock. */
export type SeekRange = { readonly start: number; readonly end: number };

/** Less than this left on one side is nowhere to skip to; a live edge wavers by about as much. */
const leastSkipSeconds = 3;

export const SeekRange = {
  /**
   * A live stream goes back only as far as the server keeps it, and forward to `edge`: the newest
   * moment that plays without stalling, when the engine names one. `undefined` before it loads.
   */
  live: (
    seekable: Pick<TimeRanges, "length" | "start" | "end">,
    edge: number | undefined,
  ): SeekRange | undefined => {
    if (seekable.length === 0) return undefined;
    const start = seekable.start(0);
    const end = seekable.end(seekable.length - 1);
    return { start, end: Math.max(start, Math.min(end, edge ?? end)) };
  },

  recorded: (durationSeconds: number): SeekRange | undefined =>
    Number.isFinite(durationSeconds) ? { start: 0, end: durationSeconds } : undefined,

  /**
   * Whether a skip each way from `at` gets anywhere. A live stream's end moves a segment at a time,
   * so being `segmentSeconds` away from it is not being behind.
   */
  skips: (range: SeekRange | undefined, at: number, segmentSeconds = 0) => ({
    back: range !== undefined && at - range.start >= leastSkipSeconds,
    forward: range !== undefined && range.end - at >= Math.max(leastSkipSeconds, segmentSeconds),
  }),
} as const;
