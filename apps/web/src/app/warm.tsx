/** Getting a page ready while the pointer rests on what opens it, so that the click is answered. */
import { Result } from "effect";
import { createContext, type ReactNode, useContext, useMemo, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { type ImageSource, ImageSourceContext } from "../components/ui";
import { heroPictures, itemPosterThumb, posterSize } from "./itemPictures";
import { makePageCache, type PageCache, type PageCaches } from "./pageCache";
import { useImagesOf } from "./serverImages";

/** Loads what a click on something would need. It never asks the server to play or convert. */
export type Warm = {
  readonly item: (item: MediaItem) => void;
  /** A library, by its section key. */
  readonly library: (sectionKey: string) => void;
  /** The pictures of a few cards that are about to be drawn. */
  readonly first: (items: readonly MediaItem[]) => Promise<unknown>;
  /** The pictures of cards that nobody has scrolled to yet, until what it returns is called. */
  readonly posters: (items: readonly MediaItem[]) => () => void;
};

type Elsewhere = { readonly servers: readonly VerifiedServer[]; readonly caches: PageCaches };
type Browsed = {
  readonly cache: PageCache;
  readonly warm: Warm;
  /** The same for another server of the account, if it is connected. */
  readonly warmOn: (machineIdentifier: string) => Warm | undefined;
};
const BrowsingContext = createContext<Browsed | undefined>(undefined);

/** How many pages are made ready at a time. A pointer that wanders on gets the next one. */
const atOnce = 2;
/** Few, so that what the viewer looks at comes first. */
const postersAtOnce = 3;
/** As many posters as a row shows on a laptop. */
const firstPosters = 8;

/** The viewer has asked their browser to go easy on the connection. */
function savesData() {
  const connection: unknown = Reflect.get(navigator, "connection");
  return (
    typeof connection === "object" &&
    connection !== null &&
    Reflect.get(connection, "saveData") === true
  );
}

/** Whether opening `item` leads to a page that lists what is in it. */
export const listsChildren = (item: MediaItem) => !Library.isPlayable(item);

/** Gets pages on `server` ready, a few at a time, with their pictures in `images`. */
function warmer(
  client: WebClient,
  server: VerifiedServer,
  cache: PageCache,
  images: ImageSource,
): Warm {
  const under = new Set<string>();
  const start = (key: string, load: () => Promise<void>) => {
    if (under.has(key) || under.size >= atOnce || savesData()) return;
    under.add(key);
    void load().finally(() => under.delete(key));
  };
  const picture = async (path: string | undefined, width: number, height: number) => {
    if (path === undefined || !path.startsWith("/")) return;
    const url = Library.imageUrl(server, path, width, height);
    await images.acquire(url);
    images.release(url);
  };
  const warm: Warm = {
    item: (item) => {
      // A photo opens as itself, and is on screen already.
      if (item.type === "photo" || item.type === "channel") return;
      const { ratingKey } = item;
      start(`item:${ratingKey}`, async () => {
        const [full] = await Promise.all([
          cache.details.read(ratingKey, () => client.details(server, ratingKey)),
          listsChildren(item)
            ? cache.children.read(ratingKey, () => client.children(server, ratingKey))
            : undefined,
        ]);
        if (Result.isFailure(full)) return;
        const { poster, backdrop } = heroPictures(full.success);
        await Promise.all([
          picture(poster.path, poster.width, poster.height),
          picture(backdrop.path, backdrop.width, backdrop.height),
        ]);
      });
    },
    first: (items) =>
      Promise.all(
        items.map((item) => picture(itemPosterThumb(item), posterSize.width, posterSize.height)),
      ),
    posters: (items) => {
      let isOver = savesData();
      const waiting = items.values();
      async function next(): Promise<void> {
        const { value: item, done } = waiting.next();
        if (isOver || done === true) return;
        await picture(itemPosterThumb(item), posterSize.width, posterSize.height);
        return next();
      }
      for (let line = 0; line < postersAtOnce; line += 1) void next();
      return () => {
        isOver = true;
      };
    },
    library: (sectionKey) =>
      start(`library:${sectionKey}`, async () => {
        const hubs = await cache.hubs.read(sectionKey, () =>
          client.sectionHubs(server, sectionKey),
        );
        if (Result.isFailure(hubs)) return;
        const first = hubs.success.flatMap(({ items }) => items).slice(0, firstPosters);
        await warm.first(first);
      }),
  };
  return warm;
}

/** The pages below read through `cache`. */
export function Browsing(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly cache: PageCache;
  /** The other servers of the account, whose libraries can be got ready from here too. */
  readonly elsewhere?: Elsewhere;
  readonly children: ReactNode;
}) {
  const { client, server, cache, elsewhere } = props;
  const images = useContext(ImageSourceContext);
  const imagesOf = useImagesOf(client);
  const value = useMemo(() => {
    const own = warmer(client, server, cache, images);
    const others = new Map<string, Warm>();
    return {
      cache,
      warm: own,
      warmOn: (id: string) => {
        if (id === server.machineIdentifier) return own;
        const other = elsewhere?.servers.find((s) => s.machineIdentifier === id);
        const ready = others.get(id);
        if (elsewhere === undefined || other === undefined || ready !== undefined) return ready;
        const made = warmer(client, other, elsewhere.caches.of(id), imagesOf(other));
        others.set(id, made);
        return made;
      },
    };
  }, [client, server.uri, server.accessToken, cache, images, imagesOf, elsewhere]);
  return <BrowsingContext.Provider value={value}>{props.children}</BrowsingContext.Provider>;
}

/** What pages have read so far. A page on its own, as in a test, keeps its own. */
export function usePageCache(): PageCache {
  const browsing = useContext(BrowsingContext);
  const [own] = useState(() => makePageCache());
  return browsing?.cache ?? own;
}

/** Gets a library on any server ready. */
export function useWarmLibrary() {
  const browsing = useContext(BrowsingContext);
  return (machineIdentifier: string, sectionKey: string) =>
    browsing?.warmOn(machineIdentifier)?.library(sectionKey);
}

export const useWarm = (): Warm | undefined => useContext(BrowsingContext)?.warm;
