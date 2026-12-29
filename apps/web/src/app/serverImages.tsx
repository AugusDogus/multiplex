import { Result } from "effect";
import { createContext, type ReactNode, useContext, useEffect, useMemo, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library } from "../client/library";
import { type ImageSource, ImageSourceContext } from "../components/ui";
import { Route } from "./router";
import { runResult } from "./run";

type Entry = {
  holders: number;
  loaded: Promise<string | undefined>;
  url: string | undefined;
  /** Asked for again, a picture that did not come is loaded again. */
  failed: boolean;
  timer: ReturnType<typeof setTimeout> | undefined;
};

/** How long an unused image stays cached, so remounts and quick scrolls reuse it. */
const keepMs = 30_000;

const ActiveServerContext = createContext<VerifiedServer | null>(null);

function serverImages(client: WebClient, server: VerifiedServer): ImageSource {
  const entries = new Map<string, Entry>();
  const load = async (url: string, entry: () => Entry | undefined) => {
    const result = await runResult(client.image(server, url));
    const now = entry();
    if (now === undefined) return undefined;
    if (Result.isFailure(result)) {
      now.failed = true;
      return undefined;
    }
    now.url = URL.createObjectURL(result.success);
    return now.url;
  };
  return {
    peek: (url) => entries.get(url)?.url,
    acquire(url) {
      const existing = entries.get(url);
      if (existing) {
        existing.holders += 1;
        if (existing.timer !== undefined) clearTimeout(existing.timer);
        existing.timer = undefined;
        if (existing.failed) {
          existing.failed = false;
          existing.loaded = load(url, () => (entries.get(url) === existing ? existing : undefined));
        }
        return existing.loaded;
      }
      const entry: Entry = {
        holders: 1,
        url: undefined,
        failed: false,
        timer: undefined,
        loaded: load(url, () => (entries.get(url) === entry ? entry : undefined)),
      };
      entries.set(url, entry);
      return entry.loaded;
    },
    release(url) {
      const entry = entries.get(url);
      if (!entry) return;
      entry.holders -= 1;
      if (entry.holders > 0) return;
      entry.timer = setTimeout(() => {
        entries.delete(url);
        if (entry.url !== undefined) URL.revokeObjectURL(entry.url);
      }, keepMs);
    },
  };
}

/** Every `Img` and `useServerImage` below loads from `server` with its token in a header. */
export function ServerImages(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly children: ReactNode;
}) {
  const { client, server } = props;
  // A refreshed catalog brings an equal server object; images loaded from it are still good.
  const source = useMemo(
    () => serverImages(client, server),
    [client, server.uri, server.accessToken],
  );
  return (
    <ActiveServerContext.Provider value={server}>
      <ImageSourceContext.Provider value={source}>{props.children}</ImageSourceContext.Provider>
    </ActiveServerContext.Provider>
  );
}

/** Addresses of things on the server shown here, which they name so that they work for others too. */
export function useServerHref(): (route: Route) => string {
  const id = useContext(ActiveServerContext)?.machineIdentifier;
  return (route) => Route.format(id === undefined ? route : Route.on(route, id));
}

/**
 * Resolves a Plex metadata path (`/library/metadata/.../thumb/...`) or external `https://` URL
 * into a displayable `blob:` or `https:` URL without ever exposing the PMS token in `<img src>`.
 */
export function useServerImage(
  path: string | undefined,
  width = 320,
  height = 480,
  /** Off, nothing is fetched from the server; artwork already loaded, or not on it, still shows. */
  enabled = true,
): string | undefined {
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

  const [shown, setShown] = useState<{
    readonly key: string | undefined;
    readonly url: string | undefined;
  }>(() => ({
    key: resolved,
    url: resolved === undefined ? undefined : isExternalHttps ? resolved : source.peek(resolved),
  }));

  useEffect(() => {
    if (resolved === undefined) {
      setShown({ key: undefined, url: undefined });
      return;
    }
    if (isExternalHttps) {
      setShown({ key: resolved, url: resolved });
      return;
    }
    if (!enabled) return;
    let live = true;
    setShown({ key: resolved, url: source.peek(resolved) });
    void source.acquire(resolved).then((url) => {
      if (live) setShown({ key: resolved, url });
    });
    return () => {
      live = false;
      source.release(resolved);
    };
  }, [source, resolved, isExternalHttps, enabled]);

  if (resolved === undefined) return undefined;
  if (isExternalHttps) return resolved;
  return shown.key === resolved ? shown.url : source.peek(resolved);
}
