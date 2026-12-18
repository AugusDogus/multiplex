import { createVirtualClock } from "@anomaly/tear/host/system";
import { ChoiceRng } from "@anomaly/tear/pbt";
import { apply, order, type Suite } from "./model";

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
  let state = { localDeviceId, commandId: 0, positionMs: 0, paused: true, lastUpdateMs: 0 };
  let pending: number | undefined;
  function deliver(event: Parameters<typeof apply>[1]) {
    const outcome = apply(state, event, drift);
    state = outcome.state;
    if (event.kind === "local_seek") pending = state.commandId;
    else if (
      pending !== undefined &&
      event.fromDeviceId === localDeviceId &&
      pending === event.commandId
    )
      pending = undefined;
    return outcome;
  }
  return { deliver, read: () => ({ ...state, pending }) };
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
  // Two writers issue simultaneous seeks. The first writer replaces its outstanding seek.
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
  const old = a.read(),
    other = b.read();
  a.deliver(seek(40000 + draw(10000)));
  const replacement = a.read();
  time.at(1 + draw(8), () => {
    const result = a.deliver(echo(old));
    check(!result.accepted && a.read().pending === 2, "stale acknowledgement cleared replacement");
  });
  time.at(10 + draw(5), () => {
    const result = a.deliver(echo(replacement));
    check(
      !result.accepted && result.reason === "self_echo" && a.read().pending === undefined,
      "self echo applied",
    );
  });
  let winner = other;
  let revision = 2;
  // Model serialized commits with out-of-order delivery to replicas. C misses every commit.
  const deliveries = [replacement, other]
    .map((claim) => ({ claim, arrival: draw(20) }))
    .toSorted((x, y) => x.arrival - y.arrival);
  for (const { claim } of deliveries) {
    winner = claim;
    const commit = { ...claim, commandId: ++revision };
    for (const client of [a, b]) {
      time.at(20 + draw(30), () => client.deliver(echo(commit)));
    }
  }
  time.at(60, () => {
    check(isolated.read().commandId === 0, "partition leaked a commit");
    isolated.deliver(echo({ ...winner, commandId: revision }));
    const stale = isolated.deliver(echo(old));
    check(!stale.accepted && stale.reason === "stale", "late packet accepted");
    for (const client of [a, b, isolated]) {
      const snapshot = client.read();
      check(
        snapshot.commandId === revision && snapshot.positionMs === winner.positionMs,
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
  const base = {
    localDeviceId: "a",
    commandId: 0,
    positionMs: 1000,
    lastUpdateMs: 0,
    paused: false,
  };
  const remote = {
    kind: "remote_state",
    fromDeviceId: "b",
    commandId: 1,
    paused: false,
    nowMs: time.now(),
  } as const;
  const soft = apply(base, { ...remote, positionMs: 1000 + time.now() + gap }, drift);
  const hard = apply(base, { ...remote, positionMs: 1000 + time.now() + 401 + draw(500) }, drift);
  check(
    soft.action === "soft_nudge" &&
      (soft.state.rate ?? 1) > 1 &&
      (soft.state.rate ?? 1) <= drift.maxRate &&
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
