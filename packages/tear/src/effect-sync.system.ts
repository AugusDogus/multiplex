/**
 * Effect fiber-scheduler test of the real `Discovery.connect` (`apps/web/src/client/discovery.ts`):
 * it probes every advertised connection of a Plex Media Server concurrently
 * (`Effect.forEach`, `concurrency: 6`) and must pick the highest-ranked one that verifies, whatever
 * order the probes run and answer in. The app runs on tear's Effect runtime (`effectHost`), so
 * `--schedule pct` chooses the probe fibers' order; the three connections are stand-in services the
 * test answers one call per step, in any order, as a verified server, an impostor or a 503.
 *
 * Planted bug `first-verified-wins`: a naive connect that races single-connection probes and keeps
 * whichever verifies first, ignoring rank.
 */
import { Effect, Result } from "effect";
import { choice, expect, reply, test, type Choice } from "@anomaly/tear/mbt";
import { effect, effectHost } from "@anomaly/tear/host/effect";
import { ClientIdentity, Endpoints, type PlexContext } from "../../../apps/web/src/client/config";
import {
  Discovery,
  type Resource,
  type VerifiedServer,
  candidates,
} from "../../../apps/web/src/client/discovery";
import { ServerUnreachable } from "../../../apps/web/src/client/errors";

const services = ["pms1", "pms2", "pms3"] as const;
type Service = (typeof services)[number];
type Answer = "verified" | "impostor" | "down";

const machineIdentifier = "multiplex-local-pms";
/** How each stand-in is advertised: pms1 is a relay, pms2 remote, pms3 local (ranked first). */
const advertised: Record<Service, { readonly local: boolean; readonly relay: boolean }> = {
  pms1: { local: false, relay: true },
  pms2: { local: false, relay: false },
  pms3: { local: true, relay: false },
};

function resource(urls: Readonly<Record<string, string>>): Resource {
  return {
    name: "Multiplex Local",
    product: "Plex Media Server",
    provides: "server",
    clientIdentifier: machineIdentifier,
    accessToken: "server-token",
    connections: services.map((name) => {
      const uri = new URL(urls[name] ?? `http://${name}.invalid`);
      return {
        protocol: "http",
        address: uri.hostname,
        port: 80,
        uri: uri.origin,
        ...advertised[name],
      };
    }),
  };
}

/** The stand-ins' addresses, as tear's switch names them. */
const switchUrls: Record<Service, string> = {
  pms1: "http://pms1.tear.test",
  pms2: "http://pms2.tear.test",
  pms3: "http://pms3.tear.test",
};

const plex = (urls: Readonly<Record<string, string>>): PlexContext => ({
  endpoints: Endpoints.emulator(urls["pms3"] ?? "http://pms3.invalid"),
  identity: ClientIdentity.make("tear-discovery"),
});

type ConnectReply =
  | { readonly kind: "Verified"; readonly uri: string }
  | { readonly kind: "Unreachable"; readonly attempts: number };

/**
 * The planted bug: every connection is probed on its own, concurrently, and the first to verify
 * (completion order) wins, so a slow local connection loses to a fast relay.
 */
const naiveConnect = (ctx: PlexContext, r: Resource) =>
  Effect.gen(function* () {
    const verified: VerifiedServer[] = [];
    const probes = yield* Effect.forEach(
      r.connections,
      (c) =>
        Discovery.connect(ctx, { ...r, connections: [c] }, "token").pipe(
          Effect.tap((server) => Effect.sync(() => verified.push(server))),
          Effect.result,
        ),
      { concurrency: 6 },
    );
    const [first] = verified;
    if (first) return first;
    return yield* new ServerUnreachable({
      name: r.name,
      machineIdentifier: r.clientIdentifier,
      attempts: probes.flatMap((p) => (Result.isFailure(p) ? p.failure.attempts : [])),
      message: `Could not verify "${r.name}" on any advertised connection.`,
    });
  });

export const discoveryHost = effectHost({
  runtime: effect({ patchBuiltins: true }),
  layer: (tear) => tear.runtime,
  act: (_action: { readonly kind: "connect" }, ctx) => {
    const r = resource(ctx.urls);
    const connect =
      ctx.bug === "first-verified-wins"
        ? naiveConnect(plex(ctx.urls), r)
        : Discovery.connect(plex(ctx.urls), r, "token");
    return Effect.result(connect).pipe(
      Effect.map((result): ConnectReply =>
        Result.isSuccess(result)
          ? { kind: "Verified", uri: result.success.uri }
          : { kind: "Unreachable", attempts: result.failure.attempts.length },
      ),
    );
  },
  observe: (ctx) => Effect.succeed({ inFlight: ctx.inFlight }),
});

type Answering = { readonly call: string; readonly answer: Answer };
/** Each action names its route: the app's node, or the stand-in whose open call it answers. */
type Act =
  | { readonly discovery: { readonly kind: "connect" } }
  | { readonly pms1: Answering }
  | { readonly pms2: Answering }
  | { readonly pms3: Answering };

const isService = (name: string): name is Service => services.some((s) => s === name);

function answering(service: Service, answer: Answering): Act {
  switch (service) {
    case "pms1":
      return { pms1: answer };
    case "pms2":
      return { pms2: answer };
    case "pms3":
      return { pms3: answer };
  }
}

function answered(a: Act): { readonly service: Service; readonly answer: Answering } | undefined {
  if ("pms1" in a) return { service: "pms1", answer: a.pms1 };
  if ("pms2" in a) return { service: "pms2", answer: a.pms2 };
  if ("pms3" in a) return { service: "pms3", answer: a.pms3 };
  return undefined;
}

type State = {
  connecting: boolean;
  /** Each stand-in's answer in this connect, in the order the test gave them. */
  answers: { service: string; answer: Answer }[];
  outcomes: string[];
};

const answerPart = (answer: Answer) =>
  answer === "down"
    ? reply.json(503, { error: "Service Unavailable" })
    : reply.json(200, {
        MediaContainer: {
          machineIdentifier: answer === "verified" ? machineIdentifier : "someone-else",
        },
      });

export default test<Act, State, { discovery: typeof discoveryHost }, typeof services>({
  id: "discovery-connect",
  description: "Concurrent connection probes pick the best verified connection in any order",
  maxSteps: 12,
  bug: "first-verified-wins",
  hosts: { discovery: discoveryHost },
  services,
  links: { discovery: [...services] },
  horizonMs: 250,
  // A trial may end while probes wait on the stand-ins' answers.
  allowPending: true,
  cover: { "best-answered-late": 10, unreachable: 5 },
  state: () => ({ connecting: false, answers: [], outcomes: [] }),
  choices(w): Choice<Act>[] {
    const out: Choice<Act>[] = [];
    if (!w.state.connecting) out.push(choice<Act>({ discovery: { kind: "connect" } }));
    for (const call of w.calls) {
      if (!isService(call.service)) continue;
      for (const answer of ["verified", "impostor", "down"] as const)
        out.push(
          choice<Act>(
            answering(call.service, { call: call.id, answer }),
            answer === "verified" ? 3 : 1,
          ),
        );
    }
    return out;
  },
  act(w, a) {
    if ("discovery" in a && a.discovery) {
      w.state.connecting = true;
      w.state.answers = [];
      w.hosts.discovery.send(a.discovery);
      return;
    }
    const given = answered(a);
    if (!given) return;
    w.state.answers.push({ service: given.service, answer: given.answer.answer });
    w.services[given.service].reply(given.answer.call, answerPart(given.answer.answer));
  },
  reply(w, _sent, value) {
    const r = value as ConnectReply;
    w.state.connecting = false;
    const answers = new Map(w.state.answers.map((a) => [a.service, a.answer]));
    // The real ranking decides who should win: the best-ranked connection that verified.
    const ranked = candidates(resource(switchUrls), Endpoints.emulator(switchUrls.pms3)).flatMap(
      (c) => (c.kind === "Try" ? [new URL(c.connection.uri).hostname.split(".")[0]] : []),
    );
    const best = ranked.find((name) => answers.get(name ?? "") === "verified");
    if (best === undefined) {
      w.state.outcomes.push("unreachable");
      expect(r, "unreachable-when-none-verify").toEqual({ kind: "Unreachable", attempts: 3 });
      return;
    }
    const firstVerified = w.state.answers.find((a) => a.answer === "verified")?.service;
    if (firstVerified !== best) w.state.outcomes.push("best-answered-late");
    expect(r, "best-verified-connection-wins").toEqual({
      kind: "Verified",
      uri: `http://${best}.tear.test`,
    });
  },
  check(w) {
    for (const label of w.state.outcomes) w.collect(label);
    if (!w.state.connecting)
      expect(w.snapshots.discovery.inFlight, "no-probe-left-open").toEqual(0);
  },
});
