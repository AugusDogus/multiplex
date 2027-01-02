/**
 * What keeps this site open without a network. It knows the files of one build and nothing else:
 * no request to Plex or to a media server ever comes through here, and nothing of an account is kept.
 */

/** One build, as `precompress.ts` found it. */
export type Site = {
  /** Changes with any file of it. */
  readonly build: string;
  /** The script that the page starts with. A page without it is of another build. */
  readonly entry: string;
  /** What the app is made of, besides its page. */
  readonly files: readonly string[];
};

type Store = Pick<Cache, "put" | "match">;
type Stores = {
  readonly open: (name: string) => Promise<Store>;
  readonly match: (address: string) => Promise<Response | undefined>;
  readonly keys: () => Promise<readonly string[]>;
  readonly delete: (name: string) => Promise<unknown>;
};
type Asked = Pick<Request, "method" | "mode" | "url">;

const prefix = "multiplex-site-";
const page = "/";
/** Longer than this nobody waits for a network that only looks alive, if the page is here. */
const patienceMs = 4_000;

/** An address that `serve.ts` answers with the app's page. Files and programs beside it are not. */
const isPage = ({ mode, method }: Asked, pathname: string) =>
  mode === "navigate" &&
  method === "GET" &&
  !/^\/(\.well-known|api|capabilities)(\/|$)/.test(pathname) &&
  !/\.[^/]*$/.test(pathname);

export function siteWorker(options: {
  readonly site: Site;
  readonly origin: string;
  readonly stores: Stores;
  readonly fetch: (address: string, init?: RequestInit) => Promise<Response>;
  readonly patienceMs?: number;
}) {
  const { site, stores, fetch } = options;
  const own = prefix + site.build;
  const kept = async () => (await stores.open(own)).match(page);

  async function get(address: string, init?: RequestInit) {
    const answer = await fetch(address, init);
    if (!answer.ok || answer.redirected) throw new Error(`${address} answered ${answer.status}`);
    return answer;
  }

  /**
   * The page as the server has it now: nobody who is online ever gets an old one. Without an answer,
   * or with one that only says that the site is down, it is the one kept here.
   */
  async function open(fresh: Promise<Response>) {
    const answered = fresh.catch(() => undefined);
    const late = new Promise<"Late">((done) =>
      setTimeout(done, options.patienceMs ?? patienceMs, "Late"),
    );
    const first = await Promise.race([answered, late]);
    if (first !== "Late" && first !== undefined && first.status < 500) return first;
    return (await kept()) ?? fresh;
  }

  return {
    /** All of the build or nothing. Until it is all here, the one before goes on. */
    install: async () => {
      try {
        const store = await stores.open(own);
        const fresh = await get(page, { cache: "reload" });
        // Another build went live meanwhile. Its own worker comes with it.
        if (!(await fresh.clone().text()).includes(site.entry))
          throw new Error(`${page} is not of build ${site.build}`);
        await Promise.all(
          site.files.map(async (address) => store.put(address, await get(address))),
        );
        await store.put(page, fresh);
      } catch (cause) {
        await stores.delete(own);
        throw cause;
      }
    },

    /** An older page may still be open and ask for its files, so the build before this one stays. */
    activate: async () => {
      const others = (await stores.keys()).filter(
        (name) => name.startsWith(prefix) && name !== own,
      );
      await Promise.all(others.slice(0, -1).map((name) => stores.delete(name)));
    },

    /** The answer to a request, or undefined for the browser to go on as if nobody were here. */
    answer: (request: Asked, fetched: () => Promise<Response>): Promise<Response> | undefined => {
      const { origin, pathname } = new URL(request.url);
      if (origin !== options.origin) return undefined;
      if (isPage(request, pathname)) return open(fetched());
      // Its name says what is in it, so any build's will do.
      if (request.method === "GET" && /^\/assets\/.+\.(js|css|woff2)$/.test(pathname))
        return stores.match(pathname).then((file) => file ?? fetched());
      return undefined;
    },
  };
}
