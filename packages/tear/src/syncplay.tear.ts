import { createVirtualClock } from "@anomaly/tear/host/system";
import { ChoiceRng } from "@anomaly/tear/pbt";
import { apply, order, type Playback, type Suite } from "./model";

function timeline() {
  const clock = createVirtualClock(0n);
  const tasks: { time: number; run: () => void }[] = [];
  return {
    now: () => Number(clock.nowNs() / 1000000n),
    at(time: number, run: () => void) {
      tasks.push({ time, run });
    },
    drain() {
      for (const { time, run } of tasks.toSorted((a, b) => a.time - b.time)) {
        clock.setNowNs(BigInt(time) * 1000000n);
        run();
      }
    },
  };
}

function peer(localDeviceId: string, drift: Suite["drift"]) {
  let state: Playback = {
    localDeviceId,
    authority: "confirmed",
    commandId: 0,
    positionMs: 0,
    paused: true,
    lastUpdateMs: 0,
  };
  function deliver(event: Parameters<typeof apply>[1]) {
    const outcome = apply(state, event, drift);
    state = outcome.state;
    return outcome;
  }
  return { deliver, read: () => state };
}

export function simulate(seed: number, { drift, rotation }: Suite) {
  const rng = new ChoiceRng(BigInt(seed));
  const draw = (bound: number) => Number(rng.below(BigInt(bound)));
  const time = timeline();
  const a = peer("a", drift),
    b = peer("b", drift),
    isolated = peer("c", drift);
  const failures: string[] = [];
  const check = (ok: boolean, reason: string) => {
    if (!ok) failures.push(reason);
  };
  // Both writers replace an outstanding seek before the first acknowledgement arrives.
  const seek = (positionMs: number) =>
    ({ kind: "local_seek", nowMs: time.now(), positionMs }) as const;
  const echo = (p: ReturnType<typeof a.read>) =>
    ({
      kind: "remote_state",
      fromDeviceId: p.localDeviceId,
      commandId: p.commandId,
      paused: p.paused,
      positionMs: p.positionMs,
      nowMs: time.now(),
    }) as const;
  a.deliver(seek(draw(10000)));
  b.deliver(seek(20000 + draw(10000)));
  const old = a.read();
  a.deliver(seek(40000 + draw(10000)));
  b.deliver(seek(60000 + draw(10000)));
  const winner = draw(2) === 0 ? a.read() : b.read();
  check(a.read().commandId === b.read().commandId && winner.commandId === 2, "unequal claims");
  time.at(1 + draw(8), () => {
    const result = a.deliver(echo(old));
    check(
      !result.accepted && result.reason === "stale" && a.read().authority === "claimed",
      "stale acknowledgement cleared replacement",
    );
  });
  // Only the server's winner is broadcast, with the original claim ID.
  for (const client of [a, b]) {
    time.at(10 + draw(20), () => {
      const mine = client.read().localDeviceId === winner.localDeviceId;
      const result = client.deliver(echo(winner));
      check(
        mine
          ? !result.accepted && result.reason === "self_echo"
          : result.accepted && result.action === "hard_seek",
        "incorrect equal-ID arbitration",
      );
    });
    time.at(30 + draw(20), () => {
      const result = client.deliver(echo(old));
      check(!result.accepted && result.reason === "stale", "reordered commit applied");
    });
  }
  time.at(60, () => {
    check(isolated.read().commandId === 0, "partition leaked a commit");
    isolated.deliver(echo(winner));
    const stale = isolated.deliver(echo(old));
    check(!stale.accepted && stale.reason === "stale", "late packet accepted");
    for (const client of [a, b, isolated]) {
      const snapshot = client.read();
      check(
        snapshot.authority === "confirmed" &&
          snapshot.commandId === winner.commandId &&
          snapshot.positionMs === winner.positionMs &&
          snapshot.paused === winner.paused,
        "replicas diverged after recovery",
      );
    }
  });

  const present = new Set<string>();
  let everyoneSince: number | undefined;
  function presence(user: string, online: boolean) {
    if (online) present.add(user);
    else present.delete(user);
    if (present.has("a") && present.has("b")) everyoneSince ??= time.now();
  }
  time.at(draw(10), () => presence("a", true));
  time.at(draw(10), () => presence("b", true));
  time.at(15, () => presence("b", false));
  time.at(16, () => check(everyoneSince !== undefined, "observer disconnect lost presence"));
  time.at(20 + draw(100), () => presence("b", true));
  time.at(10 + rotation.everyoneJoinedGraceMs, () =>
    check(
      everyoneSince !== undefined && time.now() - everyoneSince >= rotation.everyoneJoinedGraceMs,
      "driver restarted grace period",
    ),
  );

  const candidates = order(
    ["c", "b", "a", "observer"].map((deviceId) => ({
      deviceId,
      plexUserId: 1,
      canCreateRoom: deviceId !== "observer",
      isPresent: true,
    })),
  );
  const failedLeaders = draw(3);
  let leader: string | undefined;
  let electedAt = -1;
  let playing = { room: "A", episode: 1 };
  candidates.forEach((candidate, rank) => {
    time.at(rank * rotation.createStaggerMs, () => {
      if (!candidate.canCreateRoom || rank < failedLeaders || leader) return;
      leader = candidate.deviceId;
      electedAt = time.now();
      playing = { room: "B", episode: playing.episode + 1 };
    });
  });
  time.drain();
  check(
    leader === ["a", "b", "c"][failedLeaders] && electedAt === failedLeaders * 8000,
    "incorrect failover",
  );
  check(playing.room === "B" && playing.episode === 2, "rotation did not swap exactly once");

  const gap = 41 + draw(360);
  const base: Playback = {
    localDeviceId: "a",
    authority: "confirmed",
    commandId: 0,
    positionMs: 1000,
    lastUpdateMs: 0,
    paused: false,
  };
  const remote = {
    kind: "remote_state",
    fromDeviceId: "b",
    commandId: base.commandId,
    paused: false,
    nowMs: time.now(),
  } as const;
  const soft = apply(base, { ...remote, localPositionMs: 1000, positionMs: 1000 + gap }, drift);
  const hard = apply(base, { ...remote, positionMs: 1000 + time.now() + 401 + draw(500) }, drift);
  check(
    soft.action === "soft_nudge" &&
      soft.state.playbackRate === 1 + (gap / 400) * 0.03 &&
      hard.action === "hard_seek",
    "incorrect drift correction",
  );
  return {
    seed,
    winner: winner.localDeviceId,
    positionMs: winner.positionMs,
    leader: leader ?? "none",
    electedAt,
    failures,
  };
}
