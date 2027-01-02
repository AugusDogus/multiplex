/** The way to another profile from the card of a server that cannot be opened. */
import { expect, test } from "bun:test";
import { Effect } from "effect";
import { testApp } from "./testApp";

const {
  act,
  app,
  servers,
  replaceServers,
  render,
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
