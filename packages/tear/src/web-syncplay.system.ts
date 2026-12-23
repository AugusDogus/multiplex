/**
 * Browser system: the production build of `apps/web` in headless Chromium, signed in against the
 * real `@multiplex/emulate` server through tear's switch, starts a Watch Together room from the
 * home screen and toggles ready in its lobby, while `bob`, a real web client in its own process,
 * joins the same room and toggles ready too. Each step reads the page's real DOM: both seats, and
 * each viewer's readiness, must agree between the page and bob once nothing is held.
 */
import { assert, choice, env, expect, test, type Choice, type TestAction } from "@anomaly/tear/mbt";
import { emulatorHost } from "./hosts/emulator";
import { type PeerAction, type PeerSnapshot, peerHost } from "./hosts/peer";
import { type WebAction, type WebSnapshot, webHost } from "./hosts/web";

type Act = { readonly web: WebAction } | { readonly bob: PeerAction } | TestAction;
type State = {
  bobJoining: boolean;
  /** Bob's ready toggles still awaiting a reply. */
  bobReadying: number;
  held: string[];
};

const hosts = { emulator: emulatorHost, web: webHost, bob: peerHost() };
const links = ["bob>emulator", "emulator>bob"];

/** Seats sorted by username, the order bob's snapshot reports them in. */
const bySeat = (seats: readonly { readonly username: string; readonly ready: boolean }[]) =>
  seats.toSorted((x, y) => (x.username < y.username ? -1 : x.username > y.username ? 1 : 0));

const snapshots = (w: { readonly snapshots: unknown }) =>
  w.snapshots as { readonly web?: WebSnapshot; readonly bob?: PeerSnapshot };

export default test<Act, State, typeof hosts>({
  id: "web-syncplay",
  description: "The real web page and a real web client share a Watch Together room",
  maxSteps: 16,
  hosts,
  links: { web: ["emulator"], bob: ["emulator"] },
  horizonMs: 250,
  allowPending: true,
  cover: { "page-in-room": 50, "bob-in-page-room": 25 },
  state: () => ({ bobJoining: false, bobReadying: 0, held: [] }),
  choices(w): Choice<Act>[] {
    const { web: page, bob } = snapshots(w);
    if (!page || !bob) return [];
    const s = w.state;
    const web = (action: WebAction, weight = 8) => choice<Act>({ web: action }, weight);
    const out: Choice<Act>[] = [choice<Act>(env.advance(1000))];
    if (page.screen === "connect") out.push(web({ kind: "connect" }));
    if (page.screen === "linking")
      out.push(web({ kind: "approve" }), choice<Act>(env.advance(1000), 4));
    if (page.screen === "ready" && !page.room) {
      if (page.sheet === "Watch Together") out.push(web({ kind: "start-room" }));
      else if (page.sheet) out.push(web({ kind: "close-sheet" }));
      else out.push(web({ kind: "watch-together" }));
    }
    if (page.room) {
      if (!bob.joined && !s.bobJoining)
        out.push(choice<Act>({ bob: { kind: "join", room: page.room.id } }, 8));
      if (bob.open)
        out.push(choice<Act>({ bob: { kind: "ready", isReady: bob.ready !== true } }, 4));
      for (const link of links)
        out.push(choice<Act>(s.held.includes(link) ? env.release(link) : env.hold(link), 1));
    }
    return out;
  },
  act(w, a) {
    const s = w.state;
    if ("web" in a) {
      w.hosts.web.send(a.web as WebAction);
      return;
    }
    if ("bob" in a) {
      const action = a.bob as PeerAction;
      if (action.kind === "join") s.bobJoining = true;
      if (action.kind === "ready") s.bobReadying += 1;
      w.hosts.bob.send(action);
      return;
    }
    const change = (a as { env: { kind: string; link?: string } }).env;
    const link = change.link ?? "";
    if (change.kind === "hold") {
      s.held.push(link);
      w.env.hold(link);
    } else if (change.kind === "release") {
      s.held = s.held.filter((l) => l !== link);
      w.env.release(link);
    } else w.env.advance(1000);
  },
  reply(w, sent) {
    if (sent.host !== "bob") return;
    const action = sent.action as PeerAction;
    if (action.kind === "join") w.state.bobJoining = false;
    if (action.kind === "ready") w.state.bobReadying -= 1;
  },
  check(w) {
    const { web: page, bob } = snapshots(w);
    if (!page || !bob) return;
    if (page.screen === "ready") {
      expect(page.server, "signed-in-server").toEqual("Multiplex Local");
      // A room is a page of its own, so Home is only there without one.
      if (!page.room)
        assert(page.tiles > 0, "home-has-tiles", "signed in, but the home screen shows no titles");
    }
    if (!page.room) return;
    w.collect("page-in-room");
    const names = page.room.seats.map((seat) => seat.username);
    assert(new Set(names).size === names.length, "page-seats-unique", names.join(", "));
    const s = w.state;
    if (!bob.open || bob.room !== page.room.id || s.bobJoining || s.held.length > 0) return;
    if (s.bobReadying > 0) return;
    w.collect("bob-in-page-room");
    expect(page.room.seats.length, "page-shows-both-seats").toEqual(2);
    // The page and bob both read seats from the room's Set frames, so once nothing is held they
    // must agree on who is seated and who is ready, including each viewer's own toggle.
    expect(bySeat(page.room.seats), "same-seats").toEqual([...bob.seats]);
  },
});
