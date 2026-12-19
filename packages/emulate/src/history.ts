import { items } from "./catalog";

type Progress = { viewOffset: number; viewCount: number; lastViewedAt: number };

export function unsigned(value: string | null) {
  if (value === null || !/^\d+$/.test(value)) return;
  const n = Number(value);
  return Number.isSafeInteger(n) ? n : undefined;
}

export function playbackHistory() {
  const history = new Map<string, Progress>([
    ["101", { viewOffset: 30000, viewCount: 0, lastViewedAt: 1700000000 }],
  ]);

  function update(url: URL) {
    const { pathname, searchParams: q } = url;
    const timeline = pathname === "/:/timeline";
    if (!timeline && pathname !== "/:/scrobble" && pathname !== "/:/unscrobble") return;
    const key = q.get(timeline ? "ratingKey" : "key");
    if (!key || (!timeline && q.get("identifier") !== "com.plexapp.plugins.library"))
      return Response.json(
        { error: "Supply an item key and the Plex library identifier." },
        { status: 400 },
      );
    if (!items.some((item) => item.ratingKey === key))
      return Response.json({ error: "Unknown library item." }, { status: 404 });

    let viewOffset = 0;
    let viewCount = history.get(key)?.viewCount ?? 0;
    if (timeline) {
      const time = unsigned(q.get("time"));
      const duration = unsigned(q.get("duration"));
      if (
        time === undefined ||
        !duration ||
        !["playing", "paused", "stopped"].includes(q.get("state") ?? "")
      )
        return Response.json(
          {
            error:
              "Provide playing, paused or stopped, nonnegative time and positive duration in milliseconds.",
          },
          { status: 400 },
        );
      if (time >= duration * 0.9) viewCount++;
      else viewOffset = time;
    } else {
      viewCount = pathname === "/:/scrobble" ? viewCount + 1 : 0;
    }
    // Keep insertion order as a tie breaker for updates in the same Plex timestamp second.
    history.delete(key);
    history.set(key, { viewOffset, viewCount, lastViewedAt: Math.floor(Date.now() / 1000) });
    return Response.json({ MediaContainer: { size: 0 } });
  }

  function recent() {
    return Array.from(history)
      .toReversed()
      .filter(([, progress]) => progress.viewOffset > 0)
      .toSorted(([, a], [, b]) => b.lastViewedAt - a.lastViewedAt)
      .map(([key]) => key);
  }
  return {
    update,
    recent,
    get: (key: string) => history.get(key) ?? { viewCount: 0, viewOffset: 0, lastViewedAt: 0 },
  };
}
