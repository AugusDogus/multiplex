import { Result } from "effect";
import {
  createContext,
  type ReactNode,
  useCallback,
  useContext,
  useEffect,
  useMemo,
  useState,
  useSyncExternalStore,
} from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library } from "../client/library";
import { type ImageSource, ImageSourceContext } from "../components/ui";
import { cn } from "../lib/utils";
import { Route } from "./router";
import { runCancellable } from "./run";

type Entry = {
  holders: number;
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
    async function load(url: string, signal: AbortSignal, entry: () => Entry | undefined) {
      const result = await runCancellable(client.image(server, url), signal);
      const now = entry();
      if (now === undefined || result === undefined) return undefined;
      if (Result.isFailure(result)) {
        now.failed = true;
        return undefined;
      }
      now.url = URL.createObjectURL(result.success);
      now.bytes = result.success.size;
      if (now.holders === 0) {
        unused.add(keyOf(url));
        trim();
      }
      return now.url;
    }
    return {
      peek: (url) => entries.get(keyOf(url))?.url,
      acquire(url) {
        const key = keyOf(url);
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
      const connection = [server.machineIdentifier, server.uri, server.accessToken].join(" ");
      const known = sources.get(connection);
      if (known !== undefined) return known;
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

  if (resolved === undefined) return none;
  if (isExternalHttps) return shownAs(resolved);
  return answer?.of === resolved ? answer.picture : held(resolved);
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
