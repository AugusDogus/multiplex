import { describe, expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import type { Unreached } from "./openAccount";
import { otherServer, ReachBanner, ReachPage, ReachWords } from "./Reach";
import type { Reaching } from "./reconnect";
import type { Lack } from "./serverWatch";

const actions = {
  onTryAgain: () => {},
  onOpenServer: () => Promise.resolve(true),
  onChoosing: () => {},
};
const waiting = { user: "Augie", server: "Haus" };
const servers = [
  { machineIdentifier: "haus", name: "Haus", reachable: false },
  { machineIdentifier: "cabin", name: "Cabin", reachable: true },
];
const failed = (why: Unreached["why"], waitMs?: number): Reaching<Unreached> => ({
  slow: false,
  failure: { why, server: { machineIdentifier: "haus", name: "Haus" }, servers },
  next: waitMs === undefined ? { kind: "Trying" } : { kind: "Waiting", atMs: Date.now() + waitMs },
});
const page = (
  state: Reaching<Unreached>,
  who: typeof waiting | object = waiting,
  route?: Parameters<typeof ReachPage>[0]["route"],
) =>
  renderToStaticMarkup(
    <ReachPage state={state} waiting={who} route={route} {...actions} onSignOut={() => {}} />,
  );

/** Before anything has answered, on the address of `route`. */
const first = (route?: Parameters<typeof ReachPage>[0]["route"]) =>
  page({ slow: false, next: { kind: "Trying" } }, waiting, route);

describe("the page of a server that does not answer", () => {
  test("at first the page shows as a skeleton, with the server it opens and nothing over it", () => {
    const shown = first();
    expect(shown).toContain("Haus");
    expect(shown).toContain("Loading your libraries");
    expect(shown).not.toContain("Connecting");
    expect(shown).not.toContain("Try Again");
  });

  test("the skeleton is of the page that the address names", () => {
    expect(first()).toContain("Continue Watching");
    const film = first({ kind: "Item", ratingKey: "101" });
    expect(film).toContain("Loading this title");
    expect(film).not.toContain("Continue Watching");
    expect(first({ kind: "Section", sectionKey: "1" })).not.toContain("Continue Watching");
  });

  test("after six seconds it says so, and goes on trying", () => {
    const slow = page({ slow: true, next: { kind: "Trying" } });
    expect(slow).toContain("Waiting for Haus");
    expect(slow).toContain("It is taking a long time to answer. You are still signed in as Augie.");
    expect(slow).toContain("Still trying");
  });

  test("a failed try says why, when it is tried again and what the viewer can do", () => {
    const card = page(failed("Server", 3_000));
    expect(card).toContain("Cannot reach Haus");
    expect(card).toContain("It does not answer. It may be off");
    expect(card).toContain("Trying again in 3 s");
    for (const way of ["Try Again", "Choose Server", "Sign Out"]) expect(card).toContain(way);
    expect(card).not.toMatch(/sign in with plex|welcome/i);
    expect(page(failed("ServerError"))).toContain("Trying again");
    expect(page(failed("Refused"))).toContain(
      "It refuses this sign-in. Its owner may have removed your access, or it cannot check with plex.tv right now. You are still signed in as Augie.",
    );
  });

  test("another server that answers is offered, never the one that does not", () => {
    expect(otherServer(failed("Server"))?.name).toBe("Cabin");
    expect(page(failed("Server"))).toContain("Open Cabin");
    const alone = { ...failed("Server"), failure: { why: "Server" as const, servers: [] } };
    expect(otherServer(alone)).toBeUndefined();
  });

  test("every reason has words", () => {
    for (const why of ["Plex", "PlexError", "Server", "ServerError", "NoServers"] as const)
      expect(ReachWords.reason(failed(why))).toMatch(/\.$/);
    expect(ReachWords.title(failed("NoServers"), waiting)).toBe("No server to connect to");
    // It is plex.tv that is gone, not the server.
    expect(ReachWords.title(failed("Plex"), waiting)).toBe("Cannot reach plex.tv");
    expect(ReachWords.title(failed("PlexError"), waiting)).toBe("Cannot reach plex.tv");
  });
});

const banner = (state: Reaching<Unreached>, lacks?: Lack, kind: "Home" | "Page" = "Home") =>
  renderToStaticMarkup(
    <ReachBanner state={state} waiting={waiting} lacks={lacks} actions={{ kind, ...actions }} />,
  );

test("over what was here last time a banner says the same, once there is something to say", () => {
  expect(banner({ slow: false, next: { kind: "Trying" } })).toBe("");
  const shown = banner(failed("Server", 6_000));
  expect(shown).toContain("Cannot reach Haus");
  expect(shown).toContain("You are seeing what was here last time.");
  expect(shown).toContain("Open Cabin");
  expect(shown).not.toContain("Sign Out");
  // Said once: a page that has nothing does not say it again.
  expect(banner(failed("Server"), "Part")).toContain(
    "What is missing here comes as soon as it is back.",
  );
  // A page of a server that was only visited does not move Home.
  const visited = banner(failed("ServerError"), undefined, "Page");
  expect(visited).toContain("It may still be starting.");
  expect(visited).toContain("Try Again");
  expect(visited).not.toMatch(/Choose Server|Open Cabin/);
});
