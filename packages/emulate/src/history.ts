import { catalogFor, type EmulateFixture } from "./catalog";

type Progress = { viewOffset: number; viewCount: number; lastViewedAt: number };

type PlaybackSession = {
  id: string | null;
  retired: Set<string>;
  sequences: Map<string | null, number>;
  completed: boolean;
};

export function unsigned(value: string | null) {
  if (value === null || !/^\d+$/.test(value)) return;
  const n = Number(value);
  return Number.isSafeInteger(n) ? n : undefined;
}

export function playbackHistory(fixture: EmulateFixture = "default") {
  const items = catalogFor(fixture);
  const history = new Map<string, Progress>(
    fixture === "stress"
      ? [
          ["101", { viewOffset: 30000, viewCount: 0, lastViewedAt: 1700000100 }],
          ["104", { viewOffset: 65000, viewCount: 0, lastViewedAt: 1700000300 }],
          ["105", { viewOffset: 0, viewCount: 1, lastViewedAt: 1700000050 }],
          ["213", { viewOffset: 940000, viewCount: 0, lastViewedAt: 1700000200 }],
        ]
      : [["101", { viewOffset: 30000, viewCount: 0, lastViewedAt: 1700000000 }]],
  );

  const sessions = new Map<string, PlaybackSession>();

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

    const id =
      req.headers.get("X-Plex-Session-Identifier") ||
      q.get("X-Plex-Session-Identifier") ||
      q.get("session") ||
      null;
    const sequence = unsigned(q.get("sequence"));
    if (q.has("sequence") && sequence === undefined)
      return Response.json({ error: "Sequence must be a nonnegative integer." }, { status: 400 });
    let viewOffset = 0;
    let viewCount = history.get(key)?.viewCount ?? 0;
    let completed = pathname === "/:/scrobble";
    let restart = false;
    const state = q.get("state");
    if (timeline) {
      const time = unsigned(q.get("time"));
      const duration = unsigned(q.get("duration"));
      if (
        time === undefined ||
        !duration ||
        !["playing", "paused", "buffering", "stopped"].includes(state ?? "")
      )
        return Response.json(
          {
            error:
              "Provide playing, paused, buffering or stopped, nonnegative time and positive duration in milliseconds.",
          },
          { status: 400 },
        );
      // Buffering says the player is alive, not that anything more was watched: Plex accepts it and
      // the resume point, watched state and session ordering stay as the last real report left them.
      if (state === "buffering") return Response.json({ MediaContainer: { size: 0 } });
      completed = time * 10 >= duration * 9;
      if (!completed) viewOffset = time;
      // Without ordering information only an explicit play from zero signals a restart.
      restart =
        state === "playing" && time * 10 < duration && (time === 0 || sequence !== undefined);
    }

    const session = sessions.get(key) ?? {
      id: null,
      retired: new Set<string>(),
      sequences: new Map<string | null, number>(),
      completed: false,
    };
    const ok = Response.json({ MediaContainer: { size: 0 } });
    if (id && session.retired.has(id)) return ok;
    // Record ordering before ignoring a report so an older retry cannot start a replay.
    if (sequence !== undefined) {
      const source = id ?? session.id;
      if (sequence <= (session.sequences.get(source) ?? -1)) return ok;
      session.sequences.set(source, sequence);
    }
    if (id && timeline && state === "stopped") session.retired.add(id);
    if (id && id !== session.id) {
      if (timeline && viewCount > 0 && (state === "stopped" || (state === "paused" && completed)))
        return ok;
      if (session.id) session.retired.add(session.id);
      session.id = id;
      if (timeline) session.completed = false;
    }
    if (pathname === "/:/unscrobble") {
      viewCount = 0;
    } else {
      if (session.completed && (session.id !== null || !restart)) return ok;
      if (completed) viewCount++;
    }
    session.completed = completed;
    sessions.set(key, session);
    // Keep insertion order as a tie breaker for updates in the same Plex timestamp second.
    history.delete(key);
    history.set(key, { viewOffset, viewCount, lastViewedAt: Math.floor(Date.now() / 1000) });
    return ok;
  }

  function removeFromContinueWatching(key: string) {
    if (!items.some((item) => item.ratingKey === key))
      return Response.json({ error: "Unknown library item." }, { status: 404 });
    const prev = history.get(key);
    if (prev) history.set(key, { ...prev, viewOffset: 0 });
    return new Response(null, { status: 200 });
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
    removeFromContinueWatching,
    recent,
    get: (key: string) => history.get(key) ?? { viewCount: 0, viewOffset: 0, lastViewedAt: 0 },
  };
}
