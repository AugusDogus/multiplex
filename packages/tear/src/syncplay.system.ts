/**
 * Whole-system Watch Together test: the real `@multiplex/emulate` server and two real
 * `@multiplex/web` viewers (`alice`, `bob`), each in its own process, every HTTP request and
 * SyncPlay WebSocket frame through tear's switch on one virtual clock. Viewers sign in with a PIN,
 * share a room, play, pause, seek, chat and react while the test holds, releases and cuts their
 * links, advances time (room heartbeats) and restarts processes.
 *
 * At rest, with both viewers connected and nothing held, the room must agree: the same command,
 * play state, position and chat log, and every chat a viewer was told was sent must have reached
 * the room unless a cut or restart could have dropped it.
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
  chats: number;
  /**
   * Chats viewers sent, whether they were told it went out, and whether the network may have
   * dropped it (sent on a cut link the viewer still believed open, or before a cut or restart).
   */
  chatLog: { peer: PeerName; body: string; acked: boolean; droppable: boolean }[];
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
    chats: 0,
    chatLog: [],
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
        // The chat box stays on screen while disconnected; the send must fail, not vanish.
        send({ kind: "chat", body: `${peer}-${s.chats + 1}` }, 4);
        continue;
      }
      for (const positionMs of positions) send({ kind: "seek", positionMs });
      send({ kind: snap.paused ? "play" : "pause", positionMs: snap.positionMs }, 6);
      send({ kind: "chat", body: `${peer}-${s.chats + 1}` }, 6);
      send({ kind: "react", emoji: "🎉" });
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
      if (action.kind === "join" || action.kind === "reconnect")
        s.cut = s.cut.filter((p) => p !== peer);
      if (action.kind === "chat") {
        s.chats += 1;
        const open = snapshotOf(w.snapshots, peer)?.open === true;
        s.chatLog.push({
          peer,
          body: action.body,
          acked: false,
          droppable: open && s.cut.includes(peer),
        });
      }
      if (action.kind === "reconnect") s.events.push("reconnect");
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
        for (const c of s.chatLog) c.droppable = true;
        if (peer) s.cut.push(peer);
        return w.env.cut((change.between ?? []).join(">"));
      }
      case "advance":
        return w.env.advance(1000);
      case "restart": {
        const host = change.host ?? "";
        for (const c of s.chatLog) c.droppable = true;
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
    const chat = s.chatLog.find(
      (c) => c.peer === peer && c.body === (action as { body?: string }).body,
    );
    if (action.kind === "chat" && r.ok && chat) chat.acked = true;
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
      const ids = snap.chat.map((m) => m.id);
      assert(
        new Set(ids).size === ids.length,
        "chat-unique",
        `duplicate chat ids: ${ids.join(", ")}`,
      );
      const reactions = snap.reactions;
      assert(
        new Set(reactions).size === reactions.length,
        "reactions-unique",
        reactions.join(", "),
      );
    }
    // A viewer connected with nothing held has every chat it was told went out (the room
    // echoes chats to their sender and replays them on rejoin).
    for (const c of s.chatLog) {
      const snap = c.peer === "alice" ? a : b;
      const quiet =
        snap.open &&
        !s.joining.includes(c.peer) &&
        !s.held.some((l) => l.split(">").includes(c.peer));
      if (!c.acked || c.droppable || !quiet || snap.chat.length >= 20) continue;
      assert(
        snap.chat.some((m) => m.body === c.body),
        "sent-chat-reached-room",
        `${c.peer} was told "${c.body}" was sent, but the room never echoed it`,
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
      Math.abs(a.positionMs - b.positionMs) <= 1,
      "same-position",
      `alice is at ${a.positionMs} ms, bob at ${b.positionMs} ms`,
    );
    if (a.chat.length < 20 && b.chat.length < 20)
      expect(a.chat.map((m) => m.id).toSorted(), "same-chat").toEqual(
        b.chat.map((m) => m.id).toSorted(),
      );
  },
});
