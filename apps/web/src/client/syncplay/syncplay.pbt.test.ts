import { expect } from "bun:test";
import { gen, property } from "@anomaly/tear/pbt";
import { propTest } from "@anomaly/tear/pbt/bun";
import { Result } from "effect";
import type { MediaItem, Stream } from "../library";
import { Streams } from "../streams";
import { Arbiter, type ArbiterEvent, type ArbiterState, Drift } from "./arbiter";
import { Frames } from "./frames";
import { type LeaderCandidate, LeaderElection } from "./leader";
import { ChatLog, type ChatMessage, ReactionSeen } from "./social";

// Small ranges on purpose: equal command ids, equal positions and threshold boundaries come up often.
const ms = gen.int({ min: 0, max: 2000 });
const commandId = gen.int({ min: 0, max: 4 });
const peer = gen.constantFrom("alice", "bob", "carol");
const text = gen.string({ maxLength: 8 });

const decoded = (raw: string) => {
  const result = Frames.decode(raw);
  if (Result.isFailure(result))
    throw new Error(`Frames.decode rejected its own frame: ${result.failure}`);
  return result.success;
};

propTest(
  "Frames: every outbound frame decodes back to what was encoded",
  property(
    commandId,
    gen.bool(),
    gen.int({ min: 0, max: 7_200_000 }),
    gen.bool(),
    text,
    text,
    (id, paused, positionMs, doSeek, chatId, body, cx) => {
      cx.collect(paused ? "paused" : "playing");
      cx.collect(id === 0 ? "first-command" : "later-command");
      const state = decoded(Frames.state(id, paused, positionMs, doSeek));
      if (!("State" in state)) throw new Error("Frames.state did not decode as State");
      expect(state.State.commandId).toBe(id);
      expect(state.State.playstate.paused).toBe(paused);
      expect(state.State.playstate.doSeek).toBe(doSeek);
      expect(state.State.ignoringOnTheFly?.client).toBe(id);
      // Seconds on the wire: the session multiplies back by 1000.
      expect(Math.abs(state.State.playstate.position * 1000 - positionMs)).toBeLessThan(1e-6);
      const chat = decoded(Frames.chat(chatId, body));
      expect("Chat" in chat && chat.Chat.id === chatId && chat.Chat.body === body).toBe(true);
      const reaction = decoded(Frames.reaction(chatId, body));
      expect("Reaction" in reaction && reaction.Reaction.emoji === body).toBe(true);
      const hello = decoded(Frames.hello(body, chatId));
      expect(
        "Hello" in hello && hello.Hello.username === body && hello.Hello.room.name === chatId,
      ).toBe(true);
    },
  )
    .cover("paused", 20)
    .cover("playing", 20),
);

const event = gen.oneOf<ArbiterEvent>([
  gen
    .record({ nowMs: ms, from: peer, commandId, paused: gen.bool(), positionMs: ms })
    .map((e): ArbiterEvent => ({
      kind: "remote_state",
      nowMs: e.nowMs,
      fromDeviceId: e.from,
      commandId: e.commandId,
      paused: e.paused,
      positionMs: e.positionMs,
    })),
  gen
    .record({ nowMs: ms, positionMs: ms })
    .map((e): ArbiterEvent => ({ kind: "local_seek", nowMs: e.nowMs, positionMs: e.positionMs })),
  gen.record({ nowMs: ms, paused: gen.bool(), positionMs: ms }).map((e): ArbiterEvent => ({
    kind: "local_playstate",
    nowMs: e.nowMs,
    paused: e.paused,
    positionMs: e.positionMs,
  })),
]);

propTest(
  "Arbiter: the command counter never goes back and stale frames never change state",
  property(gen.array(event, { maxLength: 12 }), (events, cx) => {
    let state: ArbiterState = Arbiter.initial("alice", 0);
    for (const e of events) {
      const step = Arbiter.step(state, e);
      expect(step.state.commandId).toBeGreaterThanOrEqual(state.commandId);
      if (e.kind === "remote_state" && e.commandId < state.commandId) {
        cx.collect("stale");
        expect(step.accepted).toBe(false);
        expect(step.state).toBe(state);
      }
      if (e.kind !== "remote_state") {
        expect(step.action).toEqual({
          kind: "broadcast",
          commandId: state.commandId + 1,
          paused: step.state.paused,
          positionMs: e.positionMs,
        });
        expect(step.state.authority.kind).toBe("Claimed");
      }
      if (
        e.kind === "remote_state" &&
        state.authority.kind === "Claimed" &&
        e.commandId === state.commandId &&
        e.fromDeviceId === state.localDeviceId
      ) {
        cx.collect("self-echo");
        expect(step.accepted).toBe(false);
        expect(step.state.authority.kind).toBe("Confirmed");
      }
      if (step.accepted && e.kind === "remote_state") {
        cx.collect("adopted");
        expect(step.state.commandId).toBe(e.commandId);
        expect(step.state.positionMs).toBe(e.positionMs);
        expect(step.state.authority.kind).toBe("Confirmed");
      }
      state = step.state;
    }
  })
    .cover("stale", 5)
    .cover("adopted", 20),
);

propTest(
  "Arbiter.correct: hard seeks past the threshold, bounded nudges inside it",
  property(
    // Half the drifts land inside the hard-seek threshold, where nudges live.
    gen.frequency([
      [1, gen.int({ min: -1000, max: 1000 })],
      [1, gen.int({ min: -400, max: 400 })],
    ]),
    gen.int({ min: 0, max: 100_000 }),
    gen.bool(),
    gen.bool(),
    (drift, localMs, wasPaused, paused, cx) => {
      const action = Arbiter.correct(localMs + drift, localMs, wasPaused, paused);
      cx.collect(action.kind);
      const magnitude = Math.abs(drift);
      if (wasPaused !== paused || magnitude > Drift.hardSeekThresholdMs)
        expect(action).toEqual({ kind: "hard_seek", driftMs: drift, positionMs: localMs + drift });
      if (action.kind === "soft_nudge") {
        expect(paused).toBe(false);
        expect(magnitude).toBeGreaterThan(Drift.softThresholdMs);
        expect(action.rate).toBeGreaterThanOrEqual(Drift.minRate);
        expect(action.rate).toBeLessThanOrEqual(Drift.maxRate);
        // Behind speeds up, ahead slows down.
        expect(Math.sign(action.rate - 1)).toBe(Math.sign(drift));
        const holdMs = Arbiter.nudgeDurationMs(action);
        expect(holdMs).toBeGreaterThan(0);
        expect(holdMs).toBeLessThanOrEqual(Drift.hardSeekThresholdMs / (Drift.maxRate - 1));
      }
      if (action.kind === "none") expect(magnitude <= Drift.softThresholdMs || paused).toBe(true);
    },
  )
    .cover("soft_nudge", 10)
    .cover("hard_seek", 20),
);

const candidate = gen
  .record({
    plexUserId: gen.int({ min: 1, max: 4 }),
    deviceId: gen.constantFrom("a", "b", "c"),
    canCreateRoom: gen.bool(),
    isPresent: gen.bool(),
  })
  .map((c): LeaderCandidate => c);

propTest(
  "LeaderElection.order: a stable ranking of exactly the present participants",
  property(gen.array(candidate, { maxLength: 6 }), (candidates, cx) => {
    const ranked = LeaderElection.order(candidates);
    cx.collect(ranked.length < candidates.length ? "some-absent" : "all-present");
    expect(ranked.toSorted(byIdentity)).toEqual(
      candidates.filter((c) => c.isPresent).toSorted(byIdentity),
    );
    for (const [i, a] of ranked.entries()) {
      const b = ranked[i + 1];
      if (!b) continue;
      expect(Number(a.canCreateRoom)).toBeGreaterThanOrEqual(Number(b.canCreateRoom));
      if (a.canCreateRoom === b.canCreateRoom) expect(a.plexUserId <= b.plexUserId).toBe(true);
    }
    expect(LeaderElection.order(ranked)).toEqual(ranked);
  }).cover("some-absent", 20),
);

function byIdentity(a: LeaderCandidate, b: LeaderCandidate) {
  return (
    a.plexUserId - b.plexUserId ||
    a.deviceId.localeCompare(b.deviceId) ||
    Number(a.canCreateRoom) - Number(b.canCreateRoom)
  );
}

const message = gen
  .record({ id: gen.constantFrom("m1", "m2", "m3", "m4", "m5"), body: text })
  .map((m): ChatMessage => ({
    id: m.id,
    userId: null,
    author: "alice",
    body: m.body,
    sentAtMs: 0,
  }));

propTest(
  "ChatLog: bounded, id-unique, newest last, and replays return the same log",
  property(
    gen.int({ min: 1, max: 4 }),
    gen.array(message, { maxLength: 12 }),
    (max, messages, cx) => {
      let log = ChatLog.empty(max);
      let seen = ReactionSeen.empty(max);
      for (const m of messages) {
        const next = ChatLog.append(log, m);
        if (log.messages.some((old) => old.id === m.id)) {
          cx.collect("replay");
          expect(next).toBe(log);
        } else {
          expect(next.messages.at(-1)).toEqual(m);
          if (log.messages.length === max) cx.collect("evicted");
        }
        const ids = next.messages.map((n) => n.id);
        expect(new Set(ids).size).toBe(ids.length);
        expect(ids.length).toBeLessThanOrEqual(max);
        log = next;
        seen = ReactionSeen.add(seen, m.id);
        expect(ReactionSeen.has(seen, m.id)).toBe(true);
        expect(seen.ids.length).toBeLessThanOrEqual(max);
      }
    },
  )
    .cover("replay", 20)
    .cover("evicted", 10),
);

const stream = gen.record({
  streamType: gen.constantFrom(2, 3),
  displayTitle: gen.constantFrom("English", "English (SRT)", "Chinese (MOV_TEXT)", ""),
  language: gen.constantFrom("English", "Chinese", ""),
  codec: gen.constantFrom("srt", "mov_text", "ass", "pgs", ""),
  title: gen.constantFrom("Commentary", "SDH", ""),
  forced: gen.bool(),
  hearingImpaired: gen.bool(),
  external: gen.bool(),
  selected: gen.bool(),
});

/** Builds Plex-shaped streams, leaving out empty fields as Plex does. */
const streams = gen.array(stream, { maxLength: 6 }).map((all) =>
  all.map((s, i): Stream => ({
    id: i + 1,
    streamType: s.streamType,
    ...(s.displayTitle === "" ? {} : { displayTitle: s.displayTitle }),
    ...(s.language === "" ? {} : { language: s.language }),
    ...(s.codec === "" ? {} : { codec: s.codec }),
    ...(s.title === "" ? {} : { title: s.title }),
    ...(s.forced ? { forced: true } : {}),
    ...(s.hearingImpaired ? { hearingImpaired: true } : {}),
    ...(s.external ? { key: `/library/streams/${i + 1}` } : {}),
    ...(s.selected ? { selected: true } : {}),
  })),
);

propTest(
  "Streams.choices: one unique label per track, each extending the track's own label",
  property(streams, (all, cx) => {
    const choices = Streams.choices(all);
    const labels = choices.map((c) => c.label);
    const base = all.map((s) => Streams.label(s));
    cx.collect(new Set(base).size < base.length ? "base-collision" : "distinct");
    expect(choices.map((c) => c.stream)).toEqual(all);
    expect(new Set(labels).size).toBe(labels.length);
    for (const [i, c] of choices.entries()) expect(c.label.startsWith(base[i] ?? "")).toBe(true);
  }).cover("base-collision", 20),
);

const item = (all: readonly Stream[]): MediaItem => ({
  ratingKey: "1",
  key: "/library/metadata/1",
  type: "movie",
  title: "Film",
  Media: [{ Part: [{ id: 1, key: "/library/parts/1/file.mkv", Stream: all }] }],
});

propTest(
  "Streams.withSelection: the saved pair is exactly what the part reports as selected",
  property(streams, gen.int({ min: 0, max: 6 }), gen.int({ min: 0, max: 6 }), (all, a, s, cx) => {
    const audio = all.find((x) => x.streamType === 2 && x.id === a);
    const subtitle = all.find((x) => x.streamType === 3 && x.id === s);
    cx.assume(audio !== undefined);
    cx.collect(subtitle === undefined ? "subtitles-off" : "subtitle-on");
    const picked = Streams.withSelection(item(all), {
      audioId: String(a),
      subtitleId: subtitle === undefined ? "off" : String(s),
    });
    expect(Streams.currentAudio(picked)?.id).toBe(a);
    expect(Streams.selectedSubtitle(picked)?.id).toBe(subtitle?.id);
    expect(Streams.all(picked).filter((x) => x.selected === true).length).toBe(
      subtitle === undefined ? 1 : 2,
    );
  })
    .cover("subtitles-off", 10)
    .cover("subtitle-on", 10),
);
