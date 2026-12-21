/**
 * Concurrent model test of the real `TrackSwitch` (`apps/web/src/app/trackSwitch.ts`), wired the
 * way `Watch.tsx` wires it: picks save the stream pair on the part, plan a transcode, attach the
 * winning plan and stop stale ones. Two picks may start in the same tick (`concurrency: 2`), and
 * each save and plan settles after a drawn number of microtasks, so writes, plans and newer picks
 * interleave. The PMS part and its transcode sessions are the only stand-ins.
 *
 * Planted bug `leak-stale-plan`: the page forgets to stop a plan a newer pick made stale.
 */
import { Result } from "effect";
import {
  assert,
  choice,
  expect,
  g,
  generated,
  host,
  knownBug,
  test,
  type Choice,
} from "@anomaly/tear/mbt";
import { type StreamPair, TrackSelection } from "../../../apps/web/src/app/trackSelection";
import { type Replan, TrackSwitch } from "../../../apps/web/src/app/trackSwitch";

type Outcome = "ok" | "fail" | "lost";
type Pick = {
  readonly op: "pick";
  readonly audio: "1" | "2";
  readonly subtitle: "off" | "10" | "11";
  readonly burn: boolean;
  readonly replan: Replan;
  /** `lost`: the write lands but its reply is lost, so the switcher cannot know. */
  readonly save: Outcome;
  readonly plan: "ok" | "fail";
  readonly delay: number;
  /** Microtasks after the round starts before the viewer makes this pick. */
  readonly after: number;
};
type Act = Pick | { readonly op: "next-item" };

type Session = "live" | "attached" | "stopped";
type Planned = { readonly id: string };
type Reply =
  | {
      readonly kind: "Kept" | "Replanned";
      readonly to: TrackSelection;
      /** The part's saved pair when the switch applied. */
      readonly server: StreamPair;
    }
  | {
      readonly kind: "Failed";
      readonly selection: TrackSelection;
      readonly playing: TrackSelection;
      readonly restoreFailed: boolean;
    }
  | { readonly kind: "Superseded" }
  | { readonly kind: "NextItem" };

type Player = {
  readonly switcher: TrackSwitch;
  readonly leaky: boolean;
  /** What the player streams; changes only when a switch commits. */
  playing: TrackSelection;
  /** The part's saved stream pair on the (stand-in) PMS. */
  server: StreamPair;
  readonly sessions: Map<string, Session>;
  nextPlan: number;
  readonly outcomes: Set<string>;
};
type Snap = {
  readonly playing: TrackSelection;
  readonly server: StreamPair;
  readonly known: ReturnType<TrackSwitch["server"]>;
  readonly live: readonly string[];
  readonly attached: readonly string[];
  readonly outcomes: readonly string[];
};

const loaded: TrackSelection = {
  delivery: { kind: "Transcoded", subtitles: "off" },
  audioId: "1",
  subtitleId: "off",
};

/** Settles after `n` microtask turns. */
const ticks = (n: number): Promise<void> =>
  n <= 0 ? Promise.resolve() : Promise.resolve().then(() => ticks(n - 1));

async function pick(p: Player, a: Pick): Promise<Reply> {
  const from = p.playing;
  const to: TrackSelection = {
    delivery: { kind: "Transcoded", subtitles: a.burn && a.subtitle !== "off" ? "burn" : "off" },
    audioId: a.audio,
    subtitleId: a.subtitle,
  };
  const outcome = await p.switcher.run<Planned, string>({
    from,
    to,
    replan: a.replan,
    persist: async (streams) => {
      await ticks(a.delay);
      if (a.save === "fail") return Result.fail("selectStreams failed before the server saved");
      p.server = streams;
      return a.save === "lost"
        ? Result.fail("selectStreams reply was lost")
        : Result.succeed(undefined);
    },
    plan: async () => {
      await ticks(a.delay + 1);
      if (a.plan === "fail") return Result.fail("transcode decision failed");
      const id = `t${++p.nextPlan}`;
      p.sessions.set(id, "live");
      return Result.succeed({ id });
    },
    discard: (stale) => {
      if (!p.leaky) p.sessions.set(stale.id, "stopped");
    },
  });
  p.outcomes.add(outcome.kind);
  switch (outcome.kind) {
    case "Superseded":
      return { kind: "Superseded" };
    case "Failed":
      if (outcome.restoreError !== undefined) p.outcomes.add("restore-failed");
      return {
        kind: "Failed",
        selection: outcome.selection,
        playing: p.playing,
        restoreFailed: outcome.restoreError !== undefined,
      };
    case "Replanned":
      for (const [id, state] of p.sessions) if (state === "attached") p.sessions.set(id, "stopped");
      p.sessions.set(outcome.planned.id, "attached");
      p.playing = outcome.selection;
      return { kind: "Replanned", to, server: p.server };
    case "Kept":
      p.playing = outcome.selection;
      return { kind: "Kept", to, server: p.server };
  }
}

function perform(p: Player, a: Act): Reply | Promise<Reply> {
  if (a.op === "pick") return pick(p, a);
  // A new item loads with what plays; the old part's writes no longer count.
  p.switcher.reset();
  p.server = TrackSelection.streams(p.playing);
  return { kind: "NextItem" };
}

const sessionsIn = (p: Player, state: Session) =>
  [...p.sessions].filter(([, s]) => s === state).map(([id]) => id);

export const playerHost = host<Player, Act, Reply, Snap>({
  open: (ctx) => ({
    switcher: TrackSwitch.make(),
    leaky: ctx.bug === "leak-stale-plan",
    playing: loaded,
    server: TrackSelection.streams(loaded),
    sessions: new Map(),
    nextPlan: 0,
    outcomes: new Set(),
  }),
  act: perform,
  // Picks in one round start staggered, so a later pick can land mid-write or mid-plan.
  round: (p, actions) =>
    Promise.all(
      actions.map(async (a) => {
        await ticks(a.op === "pick" ? a.after : 0);
        return perform(p, a);
      }),
    ),
  observe: (p) => ({
    playing: p.playing,
    server: p.server,
    known: p.switcher.server(),
    live: sessionsIn(p, "live"),
    attached: sessionsIn(p, "attached"),
    outcomes: [...p.outcomes].toSorted(),
  }),
});

const pickGen = g.object({
  op: "pick" as const,
  audio: g.element(["1", "2"] as const),
  subtitle: g.element(["off", "10", "11"] as const),
  burn: g.bool(),
  replan: g.element(["IfChanged", "Always"] as const),
  save: g.frequency<Outcome>(
    [4, g.constant("ok")],
    [1, g.constant("fail")],
    [1, g.constant("lost")],
  ),
  plan: g.frequency<"ok" | "fail">([4, g.constant("ok")], [1, g.constant("fail")]),
  delay: g.int(0, 3),
  after: g.int(0, 6),
});

export default test<Act, undefined, { player: typeof playerHost }>({
  id: "track-switch",
  description: "Concurrent audio, subtitle and quality switches against the real TrackSwitch",
  maxSteps: 10,
  concurrency: 2,
  bug: "leak-stale-plan",
  hosts: { player: playerHost },
  cover: { Superseded: 20, Replanned: 50, Failed: 20, "restore-failed": 10 },
  choices(): Choice<Act>[] {
    return [generated("pick", pickGen, 6), choice<Act>({ op: "next-item" })];
  },
  act(w, a) {
    w.hosts.player.send(a);
  },
  reply(_w, _sent, value) {
    const r = value as Reply;
    if (r.kind === "Kept" || r.kind === "Replanned")
      // The switch applied only once the part held its pair (written, or already there).
      expect(r.server, "applied-pair-saved").toEqual(TrackSelection.streams(r.to));
    if (r.kind === "Failed") {
      // Real race, reported: a pick made after an earlier switch resolved but before the page
      // committed it (Watch.tsx commits in the run's `.then`) passes a stale `from`, so its failure
      // names, and its restore puts back, a pair that no longer plays. The next switch heals it.
      if (JSON.stringify(r.selection) !== JSON.stringify(r.playing))
        knownBug("stale-from-before-commit");
      expect(r.selection, "failed-keeps-playing").toEqual(r.playing);
    }
  },
  check(w) {
    const p = w.snapshots.player;
    for (const label of p.outcomes) w.collect(label);
    assert(
      p.live.length === 0,
      "no-leaked-transcode",
      `transcode sessions ${p.live.join(", ")} were planned but never attached or stopped`,
    );
    assert(p.attached.length <= 1, "one-attached-transcode", `attached: ${p.attached.join(", ")}`);
    if (p.known === null)
      expect(p.server, "untouched-part-holds-playing").toEqual(TrackSelection.streams(p.playing));
    else if (p.known.kind === "Confirmed")
      expect(p.server, "confirmed-pair-is-saved").toEqual(p.known.streams);
  },
});
