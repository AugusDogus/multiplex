import { simulation } from "./simulation";

type Timeline = {
  path: "/:/timeline";
  state: "playing" | "paused" | "stopped";
  time: number;
  duration: number;
};
type Report = Timeline | { path: "/:/scrobble" | "/:/unscrobble" };

// One Plex account and rating key. Retries carry the original send sequence.
export function watchHistory() {
  const retired = new Set<string>();
  let current: string | undefined;
  const sequences = new Map<string | undefined, number>();
  let viewCount = 0;
  let viewOffset = 0;
  let completed = false;

  return {
    deliver(sequence: number | undefined, report: Report, session?: string) {
      if (session && retired.has(session)) return;
      if (sequence !== undefined) {
        const source = session ?? current;
        if (sequence <= (sequences.get(source) ?? -1)) return;
        sequences.set(source, sequence);
      }
      if (session && report.path === "/:/timeline" && report.state === "stopped")
        retired.add(session);
      if (session && session !== current) {
        if (report.path === "/:/timeline" && viewCount > 0) {
          if (report.state === "stopped") return;
          if (report.state === "paused" && report.time * 10 >= report.duration * 9) return;
        }
        if (current) retired.add(current);
        current = session;
        if (report.path === "/:/timeline") completed = false;
      }
      if (report.path === "/:/unscrobble") {
        viewCount = 0;
        viewOffset = 0;
        completed = false;
        return;
      }
      if (report.path === "/:/timeline") {
        const restart =
          !current &&
          report.state === "playing" &&
          report.time * 10 < report.duration &&
          (report.time === 0 || sequence !== undefined);
        if (completed && !restart) return;
        if (report.time * 10 < report.duration * 9) {
          viewOffset = report.time;
          completed = false;
          return;
        }
      }
      if (completed) return;
      viewCount++;
      viewOffset = 0;
      completed = true;
    },
    metadata: () => ({ viewCount, viewOffset }),
  };
}

export function simulateTimeline(seed: number) {
  const { at, draw, now, drain, check, failures } = simulation(seed);
  const history = watchHistory();
  const duration = 120_000 + draw(1000);
  const boundary = Math.ceil((duration * 9) / 10);
  const offset = 1000 + draw(40_000);
  let sequence = 0;
  let finisher: string | undefined;

  function expectProgress(event: string, count: number, resumeMs: number) {
    const { viewCount, viewOffset } = history.metadata();
    check(
      viewCount === count && viewOffset === resumeMs,
      `${event} left count ${viewCount}, offset ${viewOffset}, expected ${count}, ${resumeMs}`,
    );
  }

  // Recreate each client from durable metadata. No local position survives.
  function start(device: string, count: number, resumeMs: number) {
    expectProgress(`${device} restart`, count, resumeMs);
    const { viewOffset } = history.metadata();
    function send(report: Report, delays: readonly number[]) {
      const id = ++sequence;
      for (const delay of delays) {
        at(now() + delay, () => {
          const before = history.metadata();
          history.deliver(id, report);
          const after = history.metadata();
          if (report.path === "/:/timeline" && after.viewCount > before.viewCount) {
            finisher ??= device;
          }
          if (before.viewCount > 0 && report.path === "/:/timeline") {
            check(
              after.viewOffset === before.viewOffset && after.viewCount === before.viewCount,
              `${device} ${report.state} changed completed playback`,
            );
          }
        });
      }
    }
    return {
      timeline(state: Timeline["state"], elapsed: number, ...delays: number[]) {
        send({ path: "/:/timeline", state, time: viewOffset + elapsed, duration }, delays);
      },
      mark(path: "/:/scrobble" | "/:/unscrobble", ...delays: number[]) {
        send({ path }, delays);
      },
    };
  }

  start("web", 0, 0).timeline("playing", offset - 1, 20 + draw(10), 80 + draw(10));
  at(5, () => start("desktop", 0, 0).timeline("paused", offset, 1 + draw(10)));
  at(30, () => {
    start("apple", 0, offset).timeline("playing", 0, 1 + draw(5), 100 + draw(20));
    start("console", 0, offset).timeline(
      "stopped",
      boundary - 1 - offset,
      6 + draw(10),
      60 + draw(10),
    );
  });

  // Race across the last millisecond before auto-scrobble. Retries span
  // both the explicit mark and a later reset.
  at(50, () => {
    for (const device of ["web", "desktop", "apple", "console"]) {
      start(device, 0, boundary - 1).timeline(
        "stopped",
        1,
        1 + draw(10),
        15 + draw(10),
        110 + draw(10),
      );
    }
  });
  at(75, () => start("desktop", 1, 0).timeline("stopped", duration, 1 + draw(5)));
  at(100, () => start("apple", 1, 0).mark("/:/scrobble", 1 + draw(10), 90 + draw(10)));
  at(150, () => start("web", 1, 0).mark("/:/unscrobble", 1 + draw(5)));
  at(200, () => start("apple", 0, 0).timeline("playing", offset, 1 + draw(10), 40 + draw(10)));
  at(220, () => start("console", 0, offset).mark("/:/unscrobble", 1 + draw(10)));
  at(250, () => start("desktop", 0, 0).timeline("playing", boundary + 1, 1 + draw(10)));
  drain();
  start("web", 1, 0);

  // A different session marks the item while both players still have reports in flight.
  const playing = { path: "/:/timeline", state: "playing", time: boundary - 1, duration } as const;
  const stopped = {
    ...playing,
    state: "stopped",
    time: boundary + draw(duration - boundary),
  } as const;
  history.deliver(undefined, stopped, "previous");
  expectProgress("late stop after anonymous completion", 1, 0);
  history.deliver(undefined, { path: "/:/unscrobble" });
  const sequenced = draw(2) === 1;
  history.deliver(sequenced ? 5 : undefined, { ...playing, time: offset }, "A");
  expectProgress("A playing", 0, offset);
  history.deliver(sequenced ? 1 : undefined, { path: "/:/scrobble" }, "B");
  expectProgress("B scrobble", 1, 0);
  // Unseen sessions can deliver their final report before earlier playing packets.
  for (const state of ["stopped", "paused"] as const) {
    const session = `late-${state}`;
    const last = 2 + draw(10);
    const arrival = now() + draw(10);
    at(arrival, () => {
      history.deliver(last, { ...stopped, state }, session);
      expectProgress(`${session} final report`, 1, 0);
    });
    for (const seq of [last - 1, last]) {
      const time = boundary + draw(duration - boundary);
      at(arrival + 1 + draw(15), () => {
        history.deliver(seq, { ...playing, time }, session);
        expectProgress(`${session} delayed playing #${seq}`, 1, 0);
      });
    }
  }
  for (const session of ["A", "B"]) {
    for (const report of [playing, stopped]) {
      at(now() + draw(20), () => {
        history.deliver(undefined, report, session);
        expectProgress(`${session} late ${report.state}`, 1, 0);
      });
    }
  }
  drain();
  history.deliver(1, playing, "C");
  expectProgress("C replay", 1, playing.time);
  history.deliver(2, stopped, "C");
  history.deliver(3, playing, "C");
  expectProgress("C delayed playing after stop", 2, 0);
  return { seed, finisher, duration, offset, failures };
}
