/**
 * Whole-system Watch Together test: the real `@multiplex/emulate` server and two real
 * `@multiplex/web` viewers (`alice`, `bob`), each in its own process, every HTTP request and
 * SyncPlay WebSocket frame through tear's switch on one virtual clock. Viewers sign in with a PIN,
 * share a room, play, pause, seek and toggle ready while the test holds, releases and cuts their
 * links, advances time (room heartbeats) and restarts processes.
 *
 * At rest, with both viewers connected and nothing held, the room must agree: the same command and
 * play state, and the same position once a tick has come since a link was held for a while. A viewer's own seat must show the last ready toggle it was told went
 * out unless a cut, restart or rejoin could have reset it, and a toggle sent while disconnected
 * must fail rather than report success.
 *
 * Holding `emulator>viewer` long enough is a silent blackhole: no frame, FIN or RST reaches the
 * viewer, so only its liveness watchdog (2s idle, 1s for a Pong) can notice and close the link.
 * The watchdog must never fire while frames still flow.
 */
import { assert, choice, env, expect, test, type Choice, type TestAction } from "@anomaly/tear/mbt";
import { emulatorHost } from "./hosts/emulator";
import { type PeerAction, type PeerReply, type PeerSnapshot, peerHost } from "./hosts/peer";

const peers = ["alice", "bob"] as const;
type PeerName = (typeof peers)[number];
const links = peers.flatMap((p) => [`${p}>emulator`, `emulator>${p}`]);

type Act = { readonly alice: PeerAction } | { readonly bob: PeerAction } | TestAction;

/** The raw `env` actions the builders make, as this test offers them. */
type EnvChange = {
  readonly kind: "hold" | "release" | "cut" | "advance" | "restart";
  readonly link?: string;
  readonly between?: readonly string[];
  readonly host?: string;
};

type State = {
  room: string | null;
  /** Viewers whose join is in flight. */
  joining: PeerName[];
  /** Viewers whose sign-in died with an emulator restart: they must join again. */
  stale: PeerName[];
  held: string[];
  /** Viewers whose link was cut and who have not reconnected or joined since. */
  cut: PeerName[];
  /** Viewers whose inbound link (`emulator>viewer`) has been held at some point. */
  silenced: PeerName[];
  /**
   * Time has passed while a link was held, and no tick has come since. A viewer gets none until it
   * has acknowledged the last change, so one that hears of it late is that much behind till then.
   */
  tickDue: boolean;
  /** Viewers whose reconnect is in flight. */
  reconnecting: PeerName[];
  /**
   * Ready toggles viewers sent, in order: the reply so far, whether the viewer was disconnected
   * (and not reconnecting) when it sent, and whether the room may have lost or reset it (sent on
   * a cut link the viewer still believed open, or before a cut, restart, rejoin or reconnect).
   */
  readyLog: {
    peer: PeerName;
    isReady: boolean;
    reply: "pending" | "sent" | "failed";
    offline: boolean;
    droppable: boolean;
  }[];
  events: string[];
};

const alice = peerHost();
const bob = peerHost();
const hosts = { emulator: emulatorHost, alice, bob };

const isPeer = (host: string): host is PeerName => host === "alice" || host === "bob";
const snapshotOf = (snapshots: unknown, peer: PeerName): PeerSnapshot | undefined =>
  (snapshots as Partial<Record<PeerName, PeerSnapshot>>)[peer];
const positions = [0, 15_000, 60_000] as const;

export default test<Act, State, typeof hosts>({
  id: "syncplay-room",
  description: "Two real web viewers in one Watch Together room on the real emulator",
  maxSteps: 20,
  bug: "swallow-send-error",
  hosts,
  links: { alice: ["emulator"], bob: ["emulator"] },
  horizonMs: 250,
  allowPending: true,
  cover: {
    settled: 40,
    "settled-after-reconnect": 3,
    "settled-after-restart": 1,
    "blackhole-detected": 1,
  },
  state: () => ({
    room: null,
    joining: [],
    stale: [],
    held: [],
    cut: [],
    silenced: [],
    tickDue: false,
    reconnecting: [],
    readyLog: [],
    events: [],
  }),
  choices(w): Choice<Act>[] {
    const out: Choice<Act>[] = [];
    const s = w.state;
    for (const peer of peers) {
      const snap = snapshotOf(w.snapshots, peer);
      if (!snap || s.joining.includes(peer)) continue;
      const send = (action: PeerAction, weight = 3) =>
        out.push(choice<Act>(peer === "alice" ? { alice: action } : { bob: action }, weight));
      if (!snap.joined || s.stale.includes(peer)) {
        if (s.room !== null) send({ kind: "join", room: s.room }, 12);
        else if (s.joining.length === 0) send({ kind: "join", room: null }, 12);
        continue;
      }
      if (!snap.open) {
        const blocked = s.held.includes(`emulator>${peer}`) || s.held.includes(`${peer}>emulator`);
        if (!blocked) send({ kind: "reconnect" }, 12);
        // The ready button stays on screen while disconnected; the send must fail, not vanish.
        send({ kind: "ready", isReady: snap.ready !== true }, 4);
        continue;
      }
      for (const positionMs of positions) send({ kind: "seek", positionMs });
      send({ kind: snap.paused ? "play" : "pause", positionMs: snap.positionMs }, 6);
      send({ kind: "ready", isReady: snap.ready !== true }, 6);
      out.push(choice<Act>(env.cut(`${peer}>emulator`), 3));
    }
    for (const link of links) {
      const held = s.held.includes(link);
      const [from, to] = link.split(">");
      const peerName = from && isPeer(from) ? from : to && isPeer(to) ? to : undefined;
      const peerSnap = peerName ? snapshotOf(w.snapshots, peerName) : undefined;
      const isInboundOpen = !held && from === "emulator" && peerSnap?.open === true;
      const weight = held ? (peerSnap && !peerSnap.open ? 20 : 2) : isInboundOpen ? 4 : 2;
      out.push(choice<Act>(held ? env.release(link) : env.hold(link), weight));
    }
    // A viewer whose inbound link is held is in a blackhole; let time run so its watchdog can tell.
    const blackholed = peers.some(
      (p) => s.held.includes(`emulator>${p}`) && snapshotOf(w.snapshots, p)?.open === true,
    );
    out.push(choice<Act>(env.advance(1000), blackholed ? 18 : 3));
    out.push(choice<Act>(env.restart("bob"), 1));
    out.push(choice<Act>(env.restart("emulator"), 1));
    return out;
  },
  act(w, a) {
    const s = w.state;
    if ("alice" in a || "bob" in a) {
      const peer: PeerName = "alice" in a ? "alice" : "bob";
      const action = ("alice" in a ? a.alice : a.bob) as PeerAction;
      if (action.kind === "join") s.joining.push(peer);
      if (action.kind === "join" || action.kind === "reconnect") {
        s.cut = s.cut.filter((p) => p !== peer);
        // A fresh Hello seats the viewer as not ready.
        for (const r of s.readyLog) if (r.peer === peer) r.droppable = true;
      }
      if (action.kind === "ready") {
        const open = snapshotOf(w.snapshots, peer)?.open === true;
        s.readyLog.push({
          peer,
          isReady: action.isReady,
          reply: "pending",
          offline: !open && !s.reconnecting.includes(peer),
          droppable: open && s.cut.includes(peer),
        });
      }
      if (action.kind === "reconnect") {
        s.reconnecting.push(peer);
        s.events.push("reconnect");
      }
      w.hosts[peer].send(action);
      return;
    }
    const change = (a as { env: EnvChange }).env;
    const link = change.link ?? "";
    switch (change.kind) {
      case "hold": {
        s.held.push(link);
        s.events.push("hold");
        const [from, to] = link.split(">");
        if (from === "emulator" && to !== undefined && isPeer(to) && !s.silenced.includes(to))
          s.silenced.push(to);
        return w.env.hold(link);
      }
      case "release":
        s.held = s.held.filter((l) => l !== link);
        return w.env.release(link);
      case "cut": {
        const peer = peers.find((p) => change.between?.includes(p));
        for (const r of s.readyLog) r.droppable = true;
        if (peer) s.cut.push(peer);
        return w.env.cut((change.between ?? []).join(">"));
      }
      case "advance":
        s.tickDue = s.held.length > 0;
        return w.env.advance(1000);
      case "restart": {
        const host = change.host ?? "";
        for (const r of s.readyLog) r.droppable = true;
        s.events.push("restart");
        if (host === "emulator") {
          // Rooms and tokens live in the emulator's memory: everyone signs in again.
          // Held links remain held in tear's switch until explicitly released.
          s.room = null;
          s.stale = [...peers];
        }
        return w.env.restart(host);
      }
    }
  },
  reply(w, sent, value) {
    if (!isPeer(sent.host)) return;
    const s = w.state;
    const peer = sent.host;
    const action = sent.action as PeerAction;
    const r = value as PeerReply;
    if (action.kind === "join") {
      s.joining = s.joining.filter((p) => p !== peer);
      if (r.ok && r.room !== undefined) {
        s.room ??= r.room;
        s.stale = s.stale.filter((p) => p !== peer);
      }
    }
    if (action.kind === "reconnect") s.reconnecting = s.reconnecting.filter((p) => p !== peer);
    const ready = s.readyLog.find((entry) => entry.peer === peer && entry.reply === "pending");
    if (action.kind === "ready" && ready) ready.reply = r.ok ? "sent" : "failed";
  },
  check(w) {
    const s = w.state;
    const a = snapshotOf(w.snapshots, "alice");
    const b = snapshotOf(w.snapshots, "bob");
    if (!a || !b) return;
    for (const [peer, snap] of [
      ["alice", a],
      ["bob", b],
    ] as const) {
      assert(
        snap.heartbeatTimeouts === 0 || s.silenced.includes(peer),
        "no-spurious-heartbeat-timeout",
        `${peer}'s watchdog closed its link ${snap.heartbeatTimeouts} time(s), but frames from the emulator were never held`,
      );
      const names = snap.seats.map((seat) => seat.username);
      assert(new Set(names).size === names.length, "seats-unique", names.join(", "));
      const mine = s.readyLog.filter((r) => r.peer === peer);
      for (const r of mine)
        assert(
          !(r.offline && r.reply === "sent"),
          "offline-ready-fails",
          `${peer} was told its ready toggle went out while it was disconnected`,
        );
      // A viewer connected with nothing held sees the room echo its last ready toggle on its own
      // seat. A missing seat is a presence race, not a readiness one.
      const quiet =
        snap.open &&
        !s.joining.includes(peer) &&
        !s.reconnecting.includes(peer) &&
        !s.held.some((l) => l.split(">").includes(peer));
      const last = mine.findLast((r) => r.reply === "sent");
      if (!quiet || snap.ready === null || mine.some((r) => r.reply === "pending")) continue;
      if (!last || last.droppable || last.offline) continue;
      assert(
        snap.ready === last.isReady,
        "sent-ready-reached-room",
        `${peer} was told it set ready=${last.isReady}, but the room echoes ready=${snap.ready}`,
      );
    }
    if (a.heartbeatTimeouts > 0 || b.heartbeatTimeouts > 0) w.collect("blackhole-detected");
    const settled =
      a.open &&
      b.open &&
      a.room === b.room &&
      s.stale.length === 0 &&
      s.joining.length === 0 &&
      s.held.length === 0;
    if (!settled) return;
    w.collect("settled");
    if (s.events.includes("reconnect")) w.collect("settled-after-reconnect");
    if (s.events.includes("restart")) w.collect("settled-after-restart");
    expect(a.commandId, "same-command").toEqual(b.commandId);
    expect(a.paused, "same-play-state").toEqual(b.paused);
    assert(
      s.tickDue || Math.abs(a.positionMs - b.positionMs) <= 1,
      "same-position",
      `alice is at ${a.positionMs} ms, bob at ${b.positionMs} ms`,
    );
  },
});
