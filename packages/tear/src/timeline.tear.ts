import { simulation } from "./simulation";

type Timeline = {
  path: "/:/timeline";
  state: "playing" | "paused" | "stopped";
  time: number;
  duration: number;
};
type Report = Timeline | { path: "/:/scrobble" | "/:/unscrobble" };

// One Plex account and rating key. The send sequence belongs to the simulated
// transport, not the Plex query. Retries carry the original sequence.
function watchHistory() {
  let lastSequence = 0;
  let viewCount = 0;
  let viewOffset = 0;
  let completed = false;

  return {
    deliver(sequence: number, report: Report) {
      if (sequence <= lastSequence) return;
      lastSequence = sequence;
      if (report.path === "/:/unscrobble") {
        viewCount = 0;
        viewOffset = 0;
        completed = false;
        return;
      }
      if (report.path === "/:/timeline") {
        // A fresh play can resume a rewatch. Repeated stops cannot start one.
        if (completed && report.state !== "playing") return;
        if (report.time * 10 < report.duration * 9) {
          viewOffset = report.time;
          completed = false;
          return;
        }
        if (completed) return;
      }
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

  // Recreate each client from durable metadata. No local position survives.
  function start(device: string, count: number, resumeMs: number) {
    const { viewCount, viewOffset } = history.metadata();
    check(
      viewCount === count && viewOffset === resumeMs,
      `${device} restarted with count ${viewCount}, offset ${viewOffset}, expected ${count}, ${resumeMs}`,
    );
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
  at(150, () => start("web", 2, 0).mark("/:/unscrobble", 1 + draw(5)));
  at(200, () => start("apple", 0, 0).timeline("playing", offset, 1 + draw(10), 40 + draw(10)));
  at(220, () => start("console", 0, offset).mark("/:/unscrobble", 1 + draw(10)));
  at(250, () => start("desktop", 0, 0).timeline("playing", boundary + 1, 1 + draw(10)));
  drain();
  start("web", 1, 0);
  return { seed, finisher, duration, offset, failures };
}
