import { Result } from "effect";
import {
  createContext,
  type ReactNode,
  useCallback,
  useContext,
  useEffect,
  useMemo,
  useRef,
  useState,
  useSyncExternalStore,
} from "react";
import { awaitedToken } from "../client/access";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library } from "../client/library";
import { type ImageSource, ImageSourceContext } from "../components/ui";
import { cn } from "../lib/utils";
import { Route } from "./router";
import { takeEarlyPicture, PictureStore } from "./pictureStore";
import { runCancellable } from "./run";

type Entry = {
  holders: number;
  /** What it is kept under. */
  readonly name: string;
  loaded: Promise<string | undefined>;
  url: string | undefined;
  bytes: number;
  /** Asked for again, a picture that did not come is loaded again. */
  failed: boolean;
  readonly stop: AbortController;
};

/**
 * How much of what is no longer on screen stays, so that a page the viewer returns to has its
 * pictures at once. That is several libraries of posters. The longest unused go first.
 */
const keepBytes = 64 * 1024 * 1024;

const ActiveServerContext = createContext<VerifiedServer | null>(null);

type ImagePool = {
  readonly client: WebClient;
  /** The pictures of one server, which are the same ones each time it is asked for. */
  readonly of: (server: VerifiedServer) => ImageSource;
  /** Has the pictures of a server that are on screen but did not come asked for again. */
  readonly renew: (machineIdentifier: string) => void;
  readonly subscribe: (listener: () => void) => () => void;
  readonly renewals: () => number;
  /** What is on screen now or near it, by the names it is kept under. */
  readonly shown: () => readonly string[];
  /** Lets go of everything: another account takes its place. */
  readonly clear: () => void;
};

function imagePool(client: WebClient): ImagePool {
  const entries = new Map<string, Entry>();
  /** The ones nobody shows, the longest unused first. */
  const unused = new Set<string>();
  const sources = new Map<string, ImageSource>();
  const listeners = new Set<() => void>();
  let renewals = 0;

  function drop(key: string) {
    const entry = entries.get(key);
    entries.delete(key);
    unused.delete(key);
    if (entry?.url !== undefined) URL.revokeObjectURL(entry.url);
  }
  function trim() {
    let bytes = [...unused].reduce((sum, key) => sum + (entries.get(key)?.bytes ?? 0), 0);
    for (const key of unused) {
      if (bytes <= keepBytes) return;
      bytes -= entries.get(key)?.bytes ?? 0;
      drop(key);
    }
  }
  function source(server: VerifiedServer, connection: string): ImageSource {
    // Servers number their pictures alike, and can even share an address.
    const keyOf = (url: string) => `${connection} ${url}`;
    /** On disk. The server can be at another address by then. */
    const nameOf = (url: string) => {
      const { pathname, search } = new URL(url);
      return `${server.machineIdentifier} ${pathname}${search}`;
    };
    async function pictureOf(url: string, signal: AbortSignal): Promise<Blob | undefined> {
      const name = nameOf(url);
      const kept = await PictureStore.get(name);
      if (kept !== undefined) return kept;
      const result = await runCancellable(client.image(server, url), signal);
      if (result === undefined || Result.isFailure(result)) return undefined;
      void PictureStore.put(name, result.success);
      return result.success;
    }
    /** One that was read before the app was there is on the very first frame. */
    function takeEarly(url: string) {
      const key = keyOf(url);
      const picture = entries.has(key) ? undefined : takeEarlyPicture(nameOf(url));
      if (picture === undefined) return;
      const { url: made, bytes } = picture;
      entries.set(key, {
        stop: new AbortController(),
        holders: 0,
        url: made,
        name: nameOf(url),
        bytes,
        failed: false,
        loaded: Promise.resolve(made),
      });
      unused.add(key);
    }
    async function load(url: string, signal: AbortSignal, entry: () => Entry | undefined) {
      const picture = await pictureOf(url, signal);
      const now = entry();
      if (now === undefined || signal.aborted) return undefined;
      if (picture === undefined) {
        now.failed = true;
        return undefined;
      }
      now.url = URL.createObjectURL(picture);
      now.bytes = picture.size;
      if (now.holders === 0) {
        unused.add(keyOf(url));
        trim();
      }
      return now.url;
    }
    return {
      peek: (url) => {
        takeEarly(url);
        return entries.get(keyOf(url))?.url;
      },
      acquire(url) {
        const key = keyOf(url);
        takeEarly(url);
        const existing = entries.get(key);
        if (existing) {
          existing.holders += 1;
          unused.delete(key);
          if (existing.failed) {
            existing.failed = false;
            existing.loaded = load(url, existing.stop.signal, () =>
              entries.get(key) === existing ? existing : undefined,
            );
          }
          return existing.loaded;
        }
        const stop = new AbortController();
        const entry: Entry = {
          stop,
          holders: 1,
          url: undefined,
          name: nameOf(url),
          bytes: 0,
          failed: false,
          loaded: load(url, stop.signal, () => (entries.get(key) === entry ? entry : undefined)),
        };
        entries.set(key, entry);
        return entry.loaded;
      },
      release(url) {
        const key = keyOf(url);
        const entry = entries.get(key);
        if (!entry) return;
        entry.holders -= 1;
        if (entry.holders > 0) return;
        if (entry.failed) return drop(key);
        if (entry.url === undefined) {
          // Out of the way of what is on screen now, unless that shows it too.
          setTimeout(() => {
            if (entry.holders > 0 || entry.url !== undefined || entries.get(key) !== entry) return;
            drop(key);
            entry.stop.abort();
          });
          return;
        }
        unused.add(key);
        trim();
      },
    };
  }
  return {
    client,
    of: (server) => {
      const nameWith = (token: string) => [server.machineIdentifier, server.uri, token].join(" ");
      const connection = nameWith(server.accessToken);
      // One that showed before plex.tv had named it goes on with the pictures it has.
      const known = sources.get(connection) ?? sources.get(nameWith(awaitedToken));
      if (known !== undefined) {
        sources.set(connection, known);
        return known;
      }
      const made = source(server, connection);
      sources.set(connection, made);
      return made;
    },
    renew: (machineIdentifier) => {
      // Whoever shows a picture takes it from the new source, where only the missing ones load.
      for (const [connection, known] of sources)
        if (connection.startsWith(`${machineIdentifier} `)) sources.set(connection, { ...known });
      renewals += 1;
      for (const listener of listeners) listener();
    },
    subscribe: (listener) => {
      listeners.add(listener);
      return () => void listeners.delete(listener);
    },
    renewals: () => renewals,
    shown: () =>
      [...entries.values()].flatMap(({ holders, url, name }) =>
        holders > 0 && url !== undefined ? [name] : [],
      ),
    clear: () => {
      const keys = [...entries.keys()];
      for (const key of keys) drop(key);
    },
  };
}

const ImagePoolContext = createContext<ImagePool | undefined>(undefined);

/** Pictures that were loaded stay for whatever is inside, also while another server is on screen. */
export function KeptImages(props: { readonly client: WebClient; readonly children: ReactNode }) {
  const pool = useMemo(() => imagePool(props.client), [props.client]);
  useEffect(() => pool.clear, [pool]);
  return <ImagePoolContext.Provider value={pool}>{props.children}</ImagePoolContext.Provider>;
}

/** The pictures of each server. Outside `KeptImages`, as in a test, they go with the caller. */
export function useImagesOf(client: WebClient): (server: VerifiedServer) => ImageSource {
  const kept = useContext(ImagePoolContext);
  const own = useMemo(() => imagePool(client), [client]);
  useEffect(() => own.clear, [own]);
  const pool = kept?.client === client ? kept : own;
  useSyncExternalStore(pool.subscribe, pool.renewals, pool.renewals);
  return pool.of;
}

/** Tells the pictures of a server that it is back. */
export function useRenewImages(client: WebClient) {
  const kept = useContext(ImagePoolContext);
  return useCallback(
    (machineIdentifier: string) => {
      if (kept?.client === client) kept.renew(machineIdentifier);
    },
    [kept, client],
  );
}

/** When the pictures of a page are noted: once it has filled, and again for a slow server. */
const settledMs = [2_000, 10_000];

/** Notes what the page at `address` shows, so that a start on it has its pictures at once. */
export function useNotedPictures(address: string | undefined) {
  const pool = useContext(ImagePoolContext);
  useEffect(() => {
    if (pool === undefined || address === undefined) return;
    const note = () => {
      const shown = pool.shown();
      if (shown.length > 0) void PictureStore.note(address, shown);
    };
    const timers = settledMs.map((ms) => setTimeout(note, ms));
    const onHidden = () => {
      if (document.visibilityState === "hidden") note();
    };
    document.addEventListener("visibilitychange", onHidden);
    return () => {
      for (const timer of timers) clearTimeout(timer);
      document.removeEventListener("visibilitychange", onHidden);
    };
  }, [pool, address]);
}

/** Every `Img` and `useServerImage` below loads from `server` with its token in a header. */
export function ServerImages(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly children: ReactNode;
}) {
  const { client, server } = props;
  // A refreshed catalog brings an equal server object; images loaded from it are still good.
  const source = useImagesOf(client)(server);
  return (
    <ActiveServerContext.Provider value={server}>
      <ImageSourceContext.Provider value={source}>{props.children}</ImageSourceContext.Provider>
    </ActiveServerContext.Provider>
  );
}

/** Loads what is inside from `server`, which may be the one that the page around it is on. */
export function OnServer(props: Parameters<typeof ServerImages>[0]) {
  const active = useContext(ActiveServerContext);
  return active?.machineIdentifier === props.server.machineIdentifier ? (
    props.children
  ) : (
    <ServerImages {...props} />
  );
}

/** Addresses of things on the server shown here, which they name so that they work for others too. */
export function useServerHref(): (route: Route) => string {
  const id = useContext(ActiveServerContext)?.machineIdentifier;
  return (route) => Route.format(id === undefined ? route : Route.on(route, id));
}

/** Where a picture stands: a page draws an empty box while it loads, and an icon in its place. */
export type ServerPicture =
  /** There is no such picture, or it did not come. */
  | { readonly kind: "None" }
  | { readonly kind: "Loading" }
  | { readonly kind: "Shown"; readonly url: string };

const none: ServerPicture = { kind: "None" };
const loading: ServerPicture = { kind: "Loading" };
const shownAs = (url: string): ServerPicture => ({ kind: "Shown", url });

/** Plex names a picture anew whenever it looks at the title again: only the number behind it. */
const isSamePicture = (one: string | undefined, other: string | undefined) =>
  one !== undefined && one.replace(/\/\d+$/, "") === other?.replace(/\/\d+$/, "");

/**
 * Resolves a Plex metadata path (`/library/metadata/.../thumb/...`) or external `https://` URL
 * into a displayable `blob:` or `https:` URL without ever exposing the PMS token in `<img src>`.
 */
export function useServerPicture(
  path: string | undefined,
  width = 320,
  height = 480,
  /** Off, nothing is fetched from the server; artwork already loaded, or not on it, still shows. */
  enabled = true,
): ServerPicture {
  const server = useContext(ActiveServerContext);
  const source = useContext(ImageSourceContext);

  const isExternalHttps =
    path !== undefined && (path.startsWith("https://") || path.startsWith("blob:"));
  const resolved =
    path === undefined
      ? undefined
      : isExternalHttps
        ? path
        : server !== null
          ? Library.imageUrl(server, path, width, height)
          : undefined;

  /** What is known without asking the server. */
  const held = (url: string): ServerPicture => {
    const now = source.peek(url);
    return now === undefined ? loading : shownAs(now);
  };
  const [answer, setAnswer] = useState<{ readonly of: string; readonly picture: ServerPicture }>();

  useEffect(() => {
    if (resolved === undefined || isExternalHttps || !enabled) return;
    let live = true;
    void source.acquire(resolved).then((url) => {
      if (live) setAnswer({ of: resolved, picture: url === undefined ? none : shownAs(url) });
    });
    return () => {
      live = false;
      setAnswer(undefined);
      source.release(resolved);
    };
  }, [source, resolved, isExternalHttps, enabled]);

  const now =
    resolved === undefined
      ? none
      : isExternalHttps
        ? shownAs(resolved)
        : answer?.of === resolved
          ? answer.picture
          : held(resolved);
  // The one that was there stays until the new one of the same thing has come.
  const last = useRef<{ readonly path: string | undefined; readonly picture: ServerPicture }>(
    undefined,
  );
  const stays =
    now.kind === "Loading" && last.current !== undefined && isSamePicture(path, last.current.path);
  const shown = stays && last.current !== undefined ? last.current.picture : now;
  if (shown.kind === "Shown" && !stays) last.current = { path, picture: shown };
  return shown;
}

/** The address of a picture once it is there, for places that look the same without it. */
export function useServerImage(...asked: Parameters<typeof useServerPicture>): string | undefined {
  const picture = useServerPicture(...asked);
  return picture.kind === "Shown" ? picture.url : undefined;
}

/** A picture in a box the page has drawn: empty while it loads, and `icon` when there is none. */
export function Picture(props: {
  readonly of: ServerPicture;
  readonly alt: string;
  readonly className?: string;
  readonly icon: ReactNode;
}) {
  const [failed, setFailed] = useState<string>();
  if (props.of.kind === "Loading") return null;
  if (props.of.kind === "None" || props.of.url === failed)
    return <div className="flex size-full items-center justify-center">{props.icon}</div>;
  const { url } = props.of;
  return (
    <img
      src={url}
      alt={props.alt}
      decoding="async"
      className={cn("size-full object-cover", props.className)}
      onError={() => setFailed(url)}
    />
  );
}
