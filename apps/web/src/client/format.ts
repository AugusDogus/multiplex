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

  /** `900 kbps`, `10.2 Mbps`. */
  bitrate: (kbps: number) => (kbps >= 1000 ? `${(kbps / 1000).toFixed(1)} Mbps` : `${kbps} kbps`),

  /** How long ago a time was, in seconds since 1970: `5m ago`, `3h ago`, `2d ago`, then its date. */
  ago: (at: number, nowMs: number = Date.now()) => {
    const minutes = Math.floor((nowMs - at * 1000) / 60_000);
    if (minutes < 1) return "Just now";
    if (minutes < 60) return `${minutes}m ago`;
    if (minutes < 24 * 60) return `${Math.floor(minutes / 60)}h ago`;
    if (minutes < 7 * 24 * 60) return `${Math.floor(minutes / (24 * 60))}d ago`;
    const day = new Date(at * 1000);
    const isThisYear = day.getFullYear() === new Date(nowMs).getFullYear();
    return day.toLocaleDateString(undefined, {
      day: "numeric",
      month: "short",
      ...(isThisYear ? {} : { year: "numeric" }),
    });
  },

  playCount: (count: number) => (count === 1 ? "1 play" : `${count} plays`),
  /** `0 items`, `1 item`, `42 items`. */
  itemCount: (count: number) => (count === 1 ? "1 item" : `${count} items`),

  albumCount: (count: number) => (count === 1 ? "1 album" : `${count} albums`),
  songCount: (count: number) => (count === 1 ? "1 song" : `${count} songs`),
  seasonCount: (count: number) => (count === 1 ? "1 season" : `${count} seasons`),
  episodeCount: (count: number) => (count === 1 ? "1 episode" : `${count} episodes`),
} as const;
