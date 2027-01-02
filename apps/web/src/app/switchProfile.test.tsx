/** The way to another profile from the card of a server that cannot be opened. */
import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import { Effect } from "effect";
import { type ReactNode, useLayoutEffect } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { Storage } from "./storage";
import { testApp } from "./testApp";
import { UnsentPlaces } from "./unsentPlaces";
import type { Notices } from "./useNotice";
import { useProgress } from "./Watch";

const {
  act,
  app,
  servers,
  replaceServers,
  render,
  openHome,
  reload,
  browser,
  until,
  shows,
  pause,
  hasButton,
  press,
} = testApp();

/** How often plex.tv was asked where the servers are. */
const tries = () => servers.plex.asked.filter((asked) => asked.includes("/resources")).length;
const signedInAs = () => app.account?.current()?.session.user.title;

/** What the lists of the card do. No dialog opens here, as its code has loaded without a page. */
function actions() {
  const { account } = app;
  if (account?.screen.kind !== "Reaching") throw new Error("The card does not show.");
  return account.reachActions(account.screen.client, account.screen.token);
}

async function open(token: string) {
  // At an address without the emulator the sign-in page asks the real plex.tv for a PIN.
  browser.happyDOM.setURL("http://127.0.0.1/?emulator=");
  await render();
  await act(async () => app.account?.openProfile(servers.client, token));
}

/** Opens the app as the Guest, whom no server is shared with, and answers the Home's profiles. */
async function openGuest() {
  await replaceServers({ guest: true });
  const { client, token } = servers;
  const home = await Effect.runPromise(client.home.users({ token }));
  const [owner, kid, guest] = home.kind === "Home" ? home.users : [];
  if (owner === undefined || kid === undefined || guest === undefined)
    throw new Error("The Home has no Guest.");
  await open(await Effect.runPromise(client.home.switchUser({ token }, guest)));
  await shows("No server to connect to");
  await until(() => hasButton("Switch Profile"), "there is no way to another profile");
  return { owner, kid };
}

test("a profile without a server gets back to the one it came from", async () => {
  const { owner } = await openGuest();
  expect(hasButton("Choose Server")).toBe(false);
  // It came after the card, and took nothing from the viewer.
  expect(document.activeElement).toBe(document.body);
  const { onChoosing, onSwitchProfile } = actions();
  await act(async () => onChoosing(true));
  await act(async () => expect(await onSwitchProfile(owner)).toBeUndefined());
  await shows("Continue Watching");
  expect(signedInAs()).toBe("Viewer 1");
});

test("nothing is tried while a profile is chosen, and a wrong PIN leaves all as it is", async () => {
  const { kid } = await openGuest();
  const { onChoosing, onSwitchProfile } = actions();
  await act(async () => onChoosing(true));
  const before = tries();
  // A network that is back tries at once, unless the viewer is choosing.
  await act(async () => window.dispatchEvent(new Event("online")));
  await act(async () =>
    expect(await onSwitchProfile(kid, "9999")).toMatchObject({
      text: expect.stringContaining("did not accept that PIN"),
    }),
  );
  expect(tries()).toBe(before);
  expect(app.account?.screen.kind).toBe("Reaching");
  await act(async () => onChoosing(false));
  await until(() => tries() > before, "the tries do not go on");
  await act(async () => onChoosing(true));
  await act(async () => expect(await onSwitchProfile(kid, "1234")).toBeUndefined());
  await shows("Continue Watching");
  expect(signedInAs()).toBe("Viewer 1999999999");
});

test("a list that was closed meanwhile switches to nobody", async () => {
  const { owner } = await openGuest();
  const { onChoosing, onSwitchProfile } = actions();
  await act(async () => onChoosing(true));
  servers.plex.delayMs = 50;
  const switched = onSwitchProfile(owner);
  await act(async () => onChoosing(false));
  await act(async () => void (await switched));
  await shows("No server to connect to");
  expect(app.account?.screen.kind).toBe("Reaching");
});

test("one profile has no other to switch to", async () => {
  servers.haus.mode = servers.cabin.mode = 503;
  servers.plex.rewrite = (path, body) => {
    if (path !== "/api/v2/home/users") return body;
    const { users, ...home } = JSON.parse(body);
    return JSON.stringify({ ...home, users: users.slice(0, 1) });
  };
  await open(servers.token);
  await shows("Cannot reach Haus");
  await until(
    () => servers.plex.asked.some((asked) => asked.includes("/home/users")),
    "the profiles were not asked for",
  );
  await pause(50);
  expect(hasButton("Switch Profile")).toBe(false);
  expect(hasButton("Choose Server")).toBe(true);
});

test("the way is there when plex.tv answers, whatever is wrong with the server", async () => {
  servers.plex.mode = 502;
  servers.haus.mode = servers.cabin.mode = 503;
  await open(servers.token);
  await shows("Cannot reach plex.tv");
  expect(hasButton("Switch Profile")).toBe(false);
  expect(hasButton("Choose Server")).toBe(true);
  servers.plex.mode = "Up";
  await press("Try Again");
  await shows("Cannot reach Haus");
  await until(() => hasButton("Switch Profile"), "there is no way to another profile");
  servers.plex.mode = 502;
  await press("Try Again");
  await shows("Cannot reach plex.tv");
  expect(hasButton("Switch Profile")).toBe(false);
});

/** Switches as the list of profiles does. */
async function switchTo(name: "owner" | "kid") {
  const { account } = app;
  const now = account?.current();
  if (account === undefined || now === undefined) throw new Error("Nobody is signed in.");
  const { client, session } = now;
  const home = await Effect.runPromise(client.home.users(session));
  const [owner, kid] = home.kind === "Home" ? home.users : [];
  const [user, pin] = name === "owner" ? [owner] : [kid, "1234"];
  if (user === undefined) throw new Error("The Home has no such profile.");
  await act(async () =>
    expect(await account.switchProfile(client, session.token, user, pin)).toBeUndefined(),
  );
}
const freshness = () =>
  app.account?.screen.kind === "Ready" ? app.account.screen.freshness : undefined;
const isLive = () => freshness() === "Live";
const rows = () => [...document.querySelectorAll("main h2")].map((row) => row.textContent);

test("a profile that is back sees its own last Home, and nothing of the one before", async () => {
  servers.account.accessToken = () => "of-the-server";
  await openHome();
  await switchTo("kid");
  await until(isLive, "the other profile did not open");
  servers.haus.rewrite = (path, body) =>
    path === "/hubs"
      ? body
          .replaceAll("home.movies.recent", "home.owners")
          .replaceAll("Recently Added Movies", "Only for the Owner")
      : body;
  await switchTo("owner");
  await until(isLive, "the first profile is not back");
  await until(() => rows().includes("Only for the Owner"), "the owner's row is missing");

  servers.haus.rewrite = (_, body) => body;
  servers.plex.delayMs = 50;
  await switchTo("kid");
  expect(freshness()).toBe("Cached");
  expect(signedInAs()).toBe("Viewer 1999999999");
  expect(rows()).toContain("Recently Added Movies");
  expect(rows()).not.toContain("Only for the Owner");
  await until(isLive, "the profile did not open again");
  expect(rows()).not.toContain("Only for the Owner");
});

test("what a profile has still to say is not said as the one that comes after", async () => {
  servers.account.accessToken = (asked) => `of-the-server-${asked}`;
  await openHome();
  await until(() => window.localStorage.getItem("mpx.catalog") !== null, "Home was not kept");
  servers.plex.delayMs = 50;
  await reload("/");
  // A player that opens now has the server as it is before plex.tv has named it.
  const before = app.account?.current();
  if (before === undefined) throw new Error("The last Home is not there.");
  await until(isLive, "the app did not open");
  const own = app.account?.current()?.catalog.server.accessToken;
  expect(own).toStartWith("of-the-server-");

  await switchTo("kid");
  await until(isLive, "the other profile did not open");
  const tokens: (string | null)[] = [];
  servers.haus.knows = (token) => {
    tokens.push(token);
    return true;
  };
  await Effect.runPromise(before.client.scrobble(before.catalog.server, "101"));
  expect(tokens).toContain(own ?? null);
});

function Viewer({ name, children }: { readonly name: string; readonly children: ReactNode }) {
  // As `useAccount` does.
  useLayoutEffect(() => UnsentPlaces.of(name), [name]);
  return children;
}

test("the place of a player that closes with its profile stays with that one", async () => {
  const player: Partial<ReturnType<typeof useProgress>> = {};
  const server = fromPartial<VerifiedServer>({ machineIdentifier: "haus" });
  const client = fromPartial<WebClient>({
    timeline: () => Effect.fail({ message: "The server is gone." }),
  });
  const film: MediaItem = {
    ratingKey: "1",
    key: "/library/metadata/1",
    type: "movie",
    title: "First Light",
    duration: 600_000,
  };
  const notices = fromPartial<Notices>({ remind: () => {}, settle: () => {} });
  function Player() {
    Object.assign(player, useProgress(client, server, film, notices));
    return null;
  }
  const { createRoot } = await import("react-dom/client");
  const root = createRoot(document.createElement("div"));
  await act(async () =>
    root.render(
      <Viewer name="anna">
        <Player />
      </Viewer>,
    ),
  );
  player.onSample?.({
    kind: "Tick",
    paused: false,
    ended: false,
    positionMs: 90_000,
    durationMs: 600_000,
    behindLiveMs: 0,
    newest: true,
  });
  await act(async () => root.render(<Viewer name="ben">{null}</Viewer>));
  const places = Storage.unsentPlaces();
  await act(async () => root.unmount());
  expect(places).toContain('"viewer":"anna"');
  expect(places).not.toContain('"viewer":"ben"');
});
