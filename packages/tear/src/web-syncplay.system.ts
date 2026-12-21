/**
 * Browser system: the production build of `apps/web` in headless Chromium, signed in against the
 * real `@multiplex/emulate` server through tear's switch, starts a Watch Together room from the
 * home screen and chats in its lobby, while `bob`, a real web client in its own process, joins the
 * same room and chats back. Each step reads the page's real DOM.
 */
import { assert, choice, env, expect, test, type Choice, type TestAction } from "@anomaly/tear/mbt";
import { emulatorHost } from "./hosts/emulator";
import { type PeerAction, type PeerReply, type PeerSnapshot, peerHost } from "./hosts/peer";
import { type WebAction, type WebSnapshot, webHost } from "./hosts/web";

type Act = { readonly web: WebAction } | { readonly bob: PeerAction } | TestAction;
type State = {
  bobJoining: boolean;
  chats: number;
  /** Chat bodies typed into the page's composer, and bob's chats the room acknowledged. */
  webChats: string[];
  bobChats: string[];
  held: string[];
};

const hosts = { emulator: emulatorHost, web: webHost, bob: peerHost() };
const links = ["bob>emulator", "emulator>bob"];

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
  state: () => ({ bobJoining: false, chats: 0, webChats: [], bobChats: [], held: [] }),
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
      if (page.sheet?.startsWith("Watch Together ·")) out.push(web({ kind: "start-room" }));
      else if (page.sheet) out.push(web({ kind: "close-sheet" }));
      else out.push(web({ kind: "watch-together" }), web({ kind: "open-rooms" }, 1));
    }
    if (page.room) {
      out.push(web({ kind: "toggle-ready" }, 2));
      out.push(web({ kind: "chat", body: `page-${s.chats + 1}` }, 4));
      if (!bob.joined && !s.bobJoining)
        out.push(choice<Act>({ bob: { kind: "join", room: page.room.id } }, 8));
      if (bob.open) {
        out.push(choice<Act>({ bob: { kind: "chat", body: `bob-${s.chats + 1}` } }, 4));
        out.push(choice<Act>({ bob: { kind: "react", emoji: "👏" } }, 1));
      }
      for (const link of links)
        out.push(choice<Act>(s.held.includes(link) ? env.release(link) : env.hold(link), 1));
    }
    return out;
  },
  act(w, a) {
    const s = w.state;
    if ("web" in a) {
      const action = a.web as WebAction;
      if (action.kind === "chat") {
        s.chats += 1;
        s.webChats.push(action.body);
      }
      w.hosts.web.send(action);
      return;
    }
    if ("bob" in a) {
      const action = a.bob as PeerAction;
      if (action.kind === "join") s.bobJoining = true;
      if (action.kind === "chat") s.chats += 1;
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
  reply(w, sent, value) {
    if (sent.host !== "bob") return;
    const action = sent.action as PeerAction;
    const r = value as PeerReply;
    if (action.kind === "join") w.state.bobJoining = false;
    if (action.kind === "chat" && r.ok) w.state.bobChats.push(action.body);
  },
  check(w) {
    const { web: page, bob } = snapshots(w);
    if (!page || !bob) return;
    if (page.screen === "ready") {
      expect(page.server, "signed-in-server").toEqual("Multiplex Local");
      assert(page.tiles > 0, "home-has-tiles", "signed in, but the home screen shows no titles");
    }
    if (!page.room) return;
    w.collect("page-in-room");
    const chat = page.room.chat;
    assert(new Set(chat).size === chat.length, "page-chat-unique", chat.join(", "));
    const s = w.state;
    if (!bob.open || bob.room !== page.room.id || s.bobJoining || s.held.length > 0) return;
    w.collect("bob-in-page-room");
    expect(page.room.seats.length, "page-shows-both-seats").toEqual(2);
    const bobBodies = bob.chat.map((m) => m.body);
    for (const body of s.webChats)
      assert(bobBodies.includes(body), "page-chat-reached-bob", `bob never got "${body}"`);
    for (const body of s.bobChats)
      assert(chat.includes(body), "bob-chat-on-page", `the page never showed bob's "${body}"`);
    expect(chat.toSorted(), "same-chat").toEqual(bobBodies.toSorted());
  },
});
