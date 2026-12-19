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

  const sessions = new Map<string, { id: string | null; completed: boolean }>();

  function update(req: Request, url: URL) {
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

    const id = req.headers.get("X-Plex-Session-Identifier") ?? q.get("X-Plex-Session-Identifier");
    const session = sessions.get(key);
    let viewOffset = 0;
    let viewCount = history.get(key)?.viewCount ?? 0;
    let completed = pathname === "/:/scrobble";
    let replay = id !== null && session?.id != null && id !== session.id;
    if (timeline) {
      const time = unsigned(q.get("time"));
      const duration = unsigned(q.get("duration"));
      const state = q.get("state");
      if (
        time === undefined ||
        !duration ||
        !["playing", "paused", "stopped"].includes(state ?? "")
      )
        return Response.json(
          {
            error:
              "Provide playing, paused or stopped, nonnegative time and positive duration in milliseconds.",
          },
          { status: 400 },
        );
      completed = time >= duration * 0.9;
      if (!completed) viewOffset = time;
      // Web omits session IDs. Only playing below the threshold starts a rewatch.
      if (id === null && state === "playing" && !completed) replay = true;
    }
    if (pathname === "/:/unscrobble") {
      sessions.delete(key);
      viewCount = 0;
    } else {
      if (session?.completed && !replay) return Response.json({ MediaContainer: { size: 0 } });
      sessions.set(key, { id: replay ? id : (id ?? session?.id ?? null), completed });
      if (completed) viewCount++;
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
