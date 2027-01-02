/** The whole app over an account with two servers that number their titles alike, for tests. */
import { afterAll, afterEach, beforeAll, beforeEach } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import type { Root } from "react-dom/client";
import { type Account, useAccount } from "./account";
import { LoadingShell } from "./LoadingShell";
import { type Page, usePage } from "./page";
import { ReachPage } from "./Reach";
import { KeptImages } from "./serverImages";
import { SignedIn } from "./SignedIn";
import { Storage } from "./storage";
import { testPage } from "./testPage";
import { testServers } from "./testServers";
import { useNotice } from "./useNotice";

type Shown = { account?: Account; page?: Page };

function App({ app }: { readonly app: Shown }) {
  const page = usePage();
  const notices = useNotice();
  const account = useAccount(page, notices);
  Object.assign(app, { account, page });
  const { screen } = account;
  if (screen.kind === "Reaching")
    return (
      <ReachPage
        // Another profile starts with nothing open.
        key={screen.token}
        client={screen.client}
        token={screen.token}
        state={screen.state}
        waiting={{}}
        shell={
          <LoadingShell
            client={screen.client}
            page={page}
            user={Storage.remembered()}
            serverName={Storage.remembered()?.server}
            onMoved={() => account.followAddress(screen.client, screen.token)}
            onSignOut={account.signOut}
          />
        }
        {...account.reachActions(screen.client, screen.token)}
        onSignOut={account.signOut}
      />
    );
  if (screen.kind !== "Ready") return null;
  return (
    <KeptImages client={screen.ready.client}>
      <SignedIn
        // Another profile starts with nothing of this one.
        key={screen.ready.session.token}
        ready={screen.ready}
        freshness={screen.freshness}
        account={account}
        page={page}
        notices={notices}
        onSignOut={account.signOut}
      />
    </KeptImages>
  );
}

const { act } = await import("react");

const text = () => document.body.textContent ?? "";
const address = () => `${window.location.pathname}${window.location.search}`;
const page = () => {
  const main = document.querySelector("main")?.textContent;
  if (main === undefined || main === null) throw new Error("There is no page.");
  return main;
};
const allNamed = (name: string) =>
  [...document.querySelectorAll("button")].filter(
    (button) => (button.getAttribute("aria-label") ?? button.textContent) === name,
  );
const hasButton = (name: string) => allNamed(name).length > 0;

/** Gives the tests of this file the app, and new servers for each of them. */
export function testApp() {
  const browser = testPage();
  const app: Shown = {};
  /** The ones of the test that runs. */
  const servers = fromPartial<Awaited<ReturnType<typeof testServers>>>({});
  let root: Root;
  const render = () => act(async () => root.render(<App app={app} />));
  async function mount() {
    const { createRoot } = await import("react-dom/client");
    root = createRoot(document.body.appendChild(document.createElement("div")));
  }
  /** Opens the address `at` as a browser that reloads does: only what it has saved is still there. */
  async function reload(at: string) {
    await act(async () => root.unmount());
    document.body.replaceChildren();
    browser.happyDOM.setURL(`http://127.0.0.1${at}`);
    await mount();
    await render();
  }
  const emulator = "VITE_MPX_EMULATOR";
  const more = {
    localStorage: browser.localStorage,
    sessionStorage: browser.sessionStorage,
    ResizeObserver: browser.ResizeObserver,
    MutationObserver: browser.MutationObserver,
    getComputedStyle: browser.getComputedStyle.bind(browser),
    Node: browser.Node,
    // Nothing is laid out here, so every card counts as in view.
    IntersectionObserver: undefined,
  };
  beforeAll(() => {
    // As in the build of the browser tests: a reload opens the emulator again.
    process.env[emulator] = "1";
    for (const [name, value] of Object.entries(more))
      Object.defineProperty(globalThis, name, { value, configurable: true, writable: true });
    // The player leaves it as it closes.
    Object.assign(browser.document, { exitFullscreen: () => Promise.resolve() });
  });
  afterAll(() => {
    Reflect.deleteProperty(process.env, emulator);
    for (const name of Object.keys(more)) Reflect.deleteProperty(globalThis, name);
  });

  const pause = (ms: number) => act(() => new Promise<void>((done) => setTimeout(done, ms)));
  async function until(holds: () => boolean, what: string) {
    for (let tries = 0; !holds(); tries++) {
      if (tries > 300) throw new Error(`${what}\n${document.body.textContent?.slice(0, 600)}`);
      await pause(10);
    }
  }

  beforeEach(async () => {
    browser.localStorage.clear();
    Object.assign(servers, await testServers());
    await mount();
  });
  afterEach(async () => {
    await act(async () => root.unmount());
    await servers.stop();
    // Whatever was still being asked fails now, and not in the next test.
    await pause(50);
    // Nor does the app go on looking for a server that this has taken away.
    app.account?.watch.stop();
    const { account } = app;
    if (account?.screen.kind === "Reaching")
      account.reachActions(account.screen.client, account.screen.token).onChoosing(true);
    document.body.replaceChildren();
  });

  const shows = (words: string) => until(() => text().includes(words), `"${words}" does not show`);
  async function click(selector: string, among = 0) {
    const element = document.querySelectorAll(selector)[among];
    if (!(element instanceof HTMLElement)) throw new Error(`There is no ${selector}`);
    await act(async () => element.click());
  }
  async function press(name: string, among = 0) {
    const button = allNamed(name)[among];
    if (button === undefined) throw new Error(`There is no ${name} button.`);
    await act(async () => button.click());
  }
  const go = (step: "back" | "forward") => act(async () => window.history[step]());

  /** Home on Haus, as it opens for this account. */
  async function openHome() {
    browser.happyDOM.setURL("http://127.0.0.1/");
    await render();
    await act(async () => app.account?.openProfile(servers.client, servers.token));
    await shows("Continue Watching");
    await until(() => app.account?.current()?.servers.length === 2, "Cabin did not join");
  }
  /** Cabin's libraries in the sidebar, which are listed soon after Home. */
  const cabinMovies = 'a[href="/library?section=1&server=cabin"]';
  async function listCabin() {
    await press("More");
    await until(
      () => document.querySelector(cabinMovies) !== null,
      "Cabin's libraries are not listed",
    );
  }

  return {
    act,
    browser,
    app,
    servers,
    /** Other servers than the usual ones, for one test. */
    replaceServers: async (options: Parameters<typeof testServers>[0]) => {
      await servers.stop();
      Object.assign(servers, await testServers(options));
    },
    render,
    reload,
    openHome,
    cabinMovies,
    listCabin,
    pause,
    until,
    shows,
    address,
    page,
    click,
    hasButton,
    press,
    go,
  };
}
