/**
 * Display formatting shared by every screen, pinned by `spec/conformance/parity.contract.json`
 * so Web, Desktop, Android, Apple and consoles print the same text. Plex durations are ms.
 */
export const Format = {
  /** `S1 · E1`. */
  episodeCode: (season: number, episode: number) => `S${season} · E${episode}`,

  /** Whole minutes rounded up: `1m`, `45m`, `1h`, `2h 1m`. */
  duration: (ms: number) => {
    const minutes = Math.max(1, Math.ceil(ms / 60_000));
    const hours = Math.floor(minutes / 60);
    if (hours === 0) return `${minutes}m`;
    return minutes % 60 === 0 ? `${hours}h` : `${hours}h ${minutes % 60}m`;
  },

  /** Time left from a resume point: `1m left`, `2h 1m left`. */
  remainingTime: (durationMs: number, viewOffsetMs: number) =>
    `${Format.duration(Math.max(0, durationMs - viewOffsetMs))} left`,

  /** `0 items`, `1 item`, `42 items`. */
  itemCount: (count: number) => (count === 1 ? "1 item" : `${count} items`),

  albumCount: (count: number) => (count === 1 ? "1 album" : `${count} albums`),
  songCount: (count: number) => (count === 1 ? "1 song" : `${count} songs`),
  seasonCount: (count: number) => (count === 1 ? "1 season" : `${count} seasons`),
  episodeCount: (count: number) => (count === 1 ? "1 episode" : `${count} episodes`),
} as const;
