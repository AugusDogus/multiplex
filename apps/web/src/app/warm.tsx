/** Getting a page ready while the pointer rests on what opens it, so that the click is answered. */
import { Result } from "effect";
import { createContext, type ReactNode, useContext, useMemo, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { ImageSourceContext } from "../components/ui";
import { heroPictures, itemPosterThumb, posterSize } from "./itemPictures";
import { makePageCache, type PageCache } from "./pageCache";

/** Loads what a click on something would need. It never asks the server to play or convert. */
export type Warm = {
  readonly item: (item: MediaItem) => void;
  /** A library on this server, by its section key. */
  readonly library: (sectionKey: string) => void;
};

const BrowsingContext = createContext<
  { readonly cache: PageCache; readonly warm: Warm } | undefined
>(undefined);

/** How many pages are made ready at a time. A pointer that wanders on gets the next one. */
const atOnce = 2;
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

/** The pages below read through `cache`. */
export function Browsing(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly cache: PageCache;
  readonly children: ReactNode;
}) {
  const { client, server, cache } = props;
  const images = useContext(ImageSourceContext);
  const value = useMemo(() => {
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
      library: (sectionKey) =>
        start(`library:${sectionKey}`, async () => {
          const hubs = await cache.hubs.read(sectionKey, () =>
            client.sectionHubs(server, sectionKey),
          );
          if (Result.isFailure(hubs)) return;
          const first = hubs.success.flatMap(({ items }) => items).slice(0, firstPosters);
          await Promise.all(
            first.map((item) =>
              picture(itemPosterThumb(item), posterSize.width, posterSize.height),
            ),
          );
        }),
    };
    return { cache, warm };
  }, [client, server.uri, server.accessToken, cache, images]);
  return <BrowsingContext.Provider value={value}>{props.children}</BrowsingContext.Provider>;
}

/** What pages have read so far. A page on its own, as in a test, keeps its own. */
export function usePageCache(): PageCache {
  const browsing = useContext(BrowsingContext);
  const [own] = useState(() => makePageCache());
  return browsing?.cache ?? own;
}

export const useWarm = (): Warm | undefined => useContext(BrowsingContext)?.warm;
