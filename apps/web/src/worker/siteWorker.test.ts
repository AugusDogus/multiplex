import { describe, expect, test } from "bun:test";
import { runInNewContext } from "node:vm";
import { retiredWorker } from "./retired";
import { type Site, siteWorker } from "./siteWorker";

const origin = "https://multiplex.test";

/** The browser's caches, as far as the worker uses them. */
function shelves() {
  const all = new Map<string, Map<string, Response>>();
  return {
    all,
    names: () => [...all.keys()],
    open: async (name: string) => {
      const store = all.get(name) ?? new Map<string, Response>();
      all.set(name, store);
      return {
        put: async (address: RequestInfo | URL, answer: Response) =>
          void store.set(String(address), answer.clone()),
        match: async (address: RequestInfo | URL) => store.get(String(address))?.clone(),
      };
    },
    match: async (address: string) => {
      for (const store of all.values()) {
        const found = store.get(address);
        if (found !== undefined) return found.clone();
      }
      return undefined;
    },
    keys: async () => [...all.keys()],
    delete: async (name: string) => all.delete(name),
  };
}

const build = (name: string): Site => ({
  build: name,
  entry: `/assets/index-${name}.js`,
  files: [`/assets/index-${name}.js`, `/assets/hls-${name}.js`],
});
const pageOf = ({ entry }: Site) => `<script type="module" src="${entry}"></script>`;

/** The site as it is now: one build, all of it or with a file missing. */
const serving = (site: Site, missing?: string) => async (address: string) => {
  if (address === "/") return new Response(pageOf(site));
  return site.files.includes(address) && address !== missing
    ? new Response(`file ${address}`)
    : new Response("Not Found", { status: 404 });
};

const stores = shelves();
const workerOf = (site: Site, fetch = serving(site), on = stores) =>
  siteWorker({ site, origin, stores: on, fetch, patienceMs: 20 });
const going = (path: string) => ({
  method: "GET",
  mode: "navigate" as const,
  url: new URL(path, origin).href,
});
const asking = (path: string) => ({ ...going(path), mode: "cors" as const });
const gone = () => Promise.reject(new TypeError("no network"));
const never = () => new Promise<Response>(() => {});
const answering =
  (body: string, status = 200) =>
  async () =>
    new Response(body, { status });
const text = async (answer: Promise<Response> | undefined) => (await answer)?.text();

describe("the site without a network", () => {
  const one = build("one");
  const worker = workerOf(one);

  test("opens every page of the app from what was kept", async () => {
    await worker.install();
    for (const path of ["/", "/item/101?server=haus", "/downloads", "/about"])
      expect(await text(worker.answer(going(path), gone))).toBe(pageOf(one));
    expect(await text(worker.answer(asking("/assets/hls-one.js"), gone))).toBe(
      "file /assets/hls-one.js",
    );
  });

  test("with a network the server's page is the one that opens, whatever is kept", async () => {
    expect(await text(worker.answer(going("/"), answering("newer")))).toBe("newer");
    // A page that does not exist is still said not to.
    const missing = answering("nothing here", 404);
    expect((await worker.answer(going("/nowhere"), missing))?.status).toBe(404);
  });

  test("a site that is down, or a network that only looks alive, does not keep the app closed", async () => {
    expect(await text(worker.answer(going("/"), answering("Bad Gateway", 502)))).toBe(pageOf(one));
    expect(await text(worker.answer(going("/"), never))).toBe(pageOf(one));
  });

  test("leaves everything else alone", () => {
    for (const path of [
      "https://plex.tv/api/v2/user",
      "https://10-0-0-2.abc.plex.direct:32400/library/parts/1/file.mp4",
      "/sw.js",
      "/favicon.svg",
      "/link-preview.jpg",
      "/assets/film-D1mirT6C.webm",
    ])
      expect(worker.answer(asking(path), gone)).toBeUndefined();
    for (const path of ["/api/unfurl?roomId=1", "/.well-known/assetlinks.json", "/licenses/x.txt"])
      expect(worker.answer(going(path), gone)).toBeUndefined();
    expect(worker.answer({ ...going("/"), method: "POST" }, gone)).toBeUndefined();
  });
});

describe("a newer build", () => {
  test("is all here or not at all, and the one before goes on", async () => {
    const on = shelves();
    const [one, two] = [build("one"), build("two")];
    await workerOf(one, serving(one), on).install();
    const half = workerOf(two, serving(two, "/assets/hls-two.js"), on);
    expect(half.install()).rejects.toThrow("/assets/hls-two.js answered 404");
    await half.install().catch(() => {});
    expect(on.names()).toEqual(["multiplex-site-one"]);
  });

  test("is not mixed with a page of another one that went live meanwhile", async () => {
    const on = shelves();
    const [two, three] = [build("two"), build("three")];
    const mixed = async (address: string) => serving(address === "/" ? three : two)(address);
    await workerOf(two, mixed, on)
      .install()
      .then(
        () => expect.unreachable(),
        (cause: unknown) => expect(String(cause)).toContain("not of build two"),
      );
    expect(on.names()).toEqual([]);
  });

  test("keeps the files of the one before for a tab that is still open, and no older", async () => {
    const on = shelves();
    await on.open("somebody-elses");
    let latest = workerOf(build("one"), undefined, on);
    for (const name of ["one", "two", "three"]) {
      latest = workerOf(build(name), undefined, on);
      await latest.install();
      await latest.activate();
    }
    expect(on.names()).toEqual(["somebody-elses", "multiplex-site-two", "multiplex-site-three"]);
    expect(await text(latest.answer(asking("/assets/hls-two.js"), gone))).toBe(
      "file /assets/hls-two.js",
    );
    expect(await text(latest.answer(going("/"), gone))).toBe(pageOf(build("three")));
  });
});

test("switched off at the server, the worker ends itself and leaves none of its files", async () => {
  const on = shelves();
  await workerOf(build("one"), undefined, on).install();
  await on.open("somebody-elses");
  const heard = new Map<string, (event: { waitUntil: (work: Promise<unknown>) => void }) => void>();
  const ended: string[] = [];
  const scope = {
    addEventListener: heard.set.bind(heard),
    skipWaiting: () => ended.push("takes over"),
    registration: { unregister: async () => ended.push("unregistered") },
  };
  runInNewContext(retiredWorker, { self: scope, caches: on });
  const work: Promise<unknown>[] = [];
  const event = { waitUntil: (until: Promise<unknown>) => void work.push(until) };
  heard.get("install")?.(event);
  heard.get("activate")?.(event);
  await Promise.all(work);
  expect(ended).toEqual(["takes over", "unregistered"]);
  expect(on.names()).toEqual(["somebody-elses"]);
  // Without a listener the browser goes to the network by itself.
  expect(heard.has("fetch")).toBe(false);
});
