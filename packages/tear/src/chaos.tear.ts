import { apply, order, type Playback, type Suite } from "./model";
import { simulation } from "./simulation";

const project = (state: Playback, now: number) =>
  state.positionMs + (state.paused ? 0 : now - state.lastUpdateMs);

export function simulateChaos(seed: number, { drift, rotation }: Suite) {
  const { at, now, draw, check, failures, drain } = simulation(seed);
  let room: Playback = {
    localDeviceId: "web",
    commandId: 1,
    authority: "confirmed",
    paused: false,
    positionMs: 1000,
    lastUpdateMs: 0,
  };
  let nudges = 0;
  let rebuffers = 0;
  let hardCorrections = 0;
  let dropped = 0;

  function player(deviceId: string, plexUserId: number, skew: number) {
    let state: Playback = { ...room, localDeviceId: deviceId };
    let confirmed = state;
    let position = state.positionMs;
    let measuredAt = now();
    let stalled = false;
    let connected = true;
    let generation = 0;

    // The decoder advances independently of the room. A nudge changes its
    // speed, but only an actual seek can replace its measured position.
    function measure() {
      if (stalled === false && state.paused === false) {
        position += (now() - measuredAt) * (1 + skew) * (state.playbackRate ?? 1);
      }
      measuredAt = now();
      return Math.round(position);
    }
    function heartbeat(snapshot: Playback) {
      const localPositionMs = measure();
      const positionMs = project(snapshot, now());
      const result = apply(
        state,
        {
          kind: "remote_state",
          fromDeviceId: snapshot.localDeviceId,
          commandId: snapshot.commandId,
          positionMs,
          paused: snapshot.paused,
          nowMs: now(),
          localPositionMs,
        },
        drift,
      );
      if (snapshot.commandId < state.commandId) {
        check(
          result.accepted === false && result.state === state,
          `${deviceId} accepted a late commit`,
        );
      }
      if (result.action === "hard_seek" && state.commandId === snapshot.commandId)
        hardCorrections++;
      state = result.state;
      if (state.authority === "confirmed") confirmed = state;
      if (result.action === "hard_seek") position = state.positionMs;
      if (result.accepted) {
        check(
          Math.abs(measure() - positionMs) <= drift.hardSeekThresholdMs,
          `${deviceId} missed a hard correction`,
        );
      }
      if (result.action === "soft_nudge") {
        const rate = state.playbackRate ?? 1;
        check(
          rate >= drift.minRate &&
            rate <= drift.maxRate &&
            (rate - 1) * (positionMs - localPositionMs) > 0,
          `${deviceId} nudged in the wrong direction`,
        );
        nudges++;
      }
    }
    function transit(delay: number, receive: () => void) {
      const sentOn = generation;
      if (connected === false) return;
      at(now() + delay, () => {
        if (sentOn === generation && connected) receive();
        else dropped++;
      });
    }
    return {
      deviceId,
      plexUserId,
      measure,
      transit,
      heartbeat,
      read: () => state,
      present: () => connected,
      seek(positionMs: number) {
        measure();
        const step = apply(state, { kind: "local_seek", positionMs, nowMs: now() }, drift);
        state = step.state;
        position = state.positionMs;
        return state;
      },
      stall(value: boolean) {
        measure();
        stalled = value;
        if (value) rebuffers++;
      },
      restoreClock() {
        measure();
        skew = 0;
      },
      disconnect() {
        connected = false;
        generation++;
        // Unacknowledged IDs belong to the dead socket. The join snapshot
        // may legitimately have a lower ID than the last optimistic seek.
        state = confirmed;
      },
      reconnect() {
        connected = true;
        heartbeat(room);
      },
    };
  }

  const desktopFirst = draw(2) === 0;
  const web = player("web", 1, 0.02);
  const desktop = player("desktop", desktopFirst ? 2 : 3, -0.02);
  const apple = player("apple", desktopFirst ? 3 : 2, 0.01);
  const consolePeer = player("console", 4, -0.01);
  const peers = [web, desktop, apple, consolePeer];
  function broadcast() {
    const snapshot = room;
    for (const peer of peers) peer.transit(1 + draw(90), () => peer.heartbeat(snapshot));
  }
  for (let tick = 1000; tick <= 60_000; tick += 1000) at(tick, broadcast);
  for (const peer of peers) {
    for (let start = 4000 + draw(500); start < 20_000; start += 6000) {
      at(start, () => peer.stall(true));
      at(start + 550 + draw(350), () => peer.stall(false));
    }
  }

  // After faults cease, allow proportional rate correction to settle without
  // another seek or pause hiding residual drift.
  at(24_000, () => {
    for (const peer of peers) peer.restoreClock();
  });

  function commit(claim: Playback) {
    if (claim.commandId <= room.commandId) return;
    room = { ...claim, authority: "confirmed" };
    broadcast();
  }

  // Two lost scrub writes would otherwise outrank the successor's command.
  at(7800, () => {
    for (const position of [50_000, 80_000]) {
      const claim = consolePeer.seek(position);
      consolePeer.transit(4000 + draw(500), () => commit(claim));
    }
    check(consolePeer.read().authority === "claimed", "scrub never claimed authority");
    consolePeer.disconnect();
    check(consolePeer.read().authority === "confirmed", "abandoned claim survived disconnect");
    const stale = room;
    desktop.transit(1600, () => desktop.heartbeat(stale));
  });

  let elections = 0;
  const target = 20_000 + draw(10_000);
  at(8000, () => {
    web.disconnect();
    const roster = peers.map((peer) => ({
      deviceId: peer.deviceId,
      plexUserId: peer.plexUserId,
      isPresent: peer.present(),
      canCreateRoom: peer !== consolePeer,
    }));
    for (const [rank, candidate] of order(roster).entries()) {
      const peer = peers.find((p) => p.deviceId === candidate.deviceId);
      if (peer === undefined || candidate.canCreateRoom === false) continue;
      at(now() + rank * rotation.createStaggerMs + draw(50), () => {
        if (peer.read().commandId > 1) return;
        elections++;
        const claim = peer.seek(target);
        peer.transit(1 + draw(90), () => commit(claim));
      });
    }
  });
  at(11_000, () => {
    check(
      web.read().commandId === 1 && consolePeer.read().commandId === 1,
      "partition leaked a commit",
    );
    web.reconnect();
    consolePeer.reconnect();
    check(
      consolePeer.read().commandId === 2 && consolePeer.measure() === project(room, now()),
      "rejoin failed to replace speculative scrub with room state",
    );
  });

  drain();
  check(
    elections === 1 &&
      room.localDeviceId === (desktopFirst ? "desktop" : "apple") &&
      room.positionMs === target &&
      room.commandId === 2,
    "failover did not produce a single winner",
  );
  check(
    dropped >= 2 && nudges > 0 && rebuffers > 0 && hardCorrections > 0,
    "missed transport or clock fault",
  );
  const targetMs = project(room, now());
  const positions = peers.map((peer) => {
    const state = peer.read();
    check(
      state.authority === "confirmed" &&
        state.commandId === room.commandId &&
        state.paused === room.paused &&
        project(state, now()) === targetMs,
      `${peer.deviceId} room timeline diverged`,
    );
    const measured = peer.measure();
    check(
      Math.abs(measured - targetMs) <= drift.softThresholdMs,
      `${peer.deviceId} player outside tolerance`,
    );
    return measured;
  });
  check(
    Math.max(...positions) - Math.min(...positions) <= 2 * drift.softThresholdMs,
    "players diverged",
  );
  return {
    seed,
    leader: room.localDeviceId,
    targetMs,
    positions,
    dropped,
    nudges,
    hardCorrections,
    rebuffers,
    failures,
  };
}
