import { Result } from "effect";
import { type ReactNode, useMemo } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import { type ImageSource, ImageSourceContext } from "../components/ui";
import { runResult } from "./run";

type Entry = {
  holders: number;
  readonly loaded: Promise<string | undefined>;
  url: string | undefined;
  timer: ReturnType<typeof setTimeout> | undefined;
};

/** How long an unused image stays cached, so remounts and quick scrolls reuse it. */
const keepMs = 30_000;

/**
 * Artwork from one media server, fetched with its token in a header and shown through `blob:`
 * URLs, so no token ever sits in an `<img src>`. Each URL is fetched once while anything shows it
 * and released a while after the last one stops. A failed load shows the image's fallback.
 */
function serverImages(client: WebClient, server: VerifiedServer): ImageSource {
  const entries = new Map<string, Entry>();
  return {
    peek: (url) => entries.get(url)?.url,
    acquire(url) {
      const existing = entries.get(url);
      if (existing) {
        existing.holders += 1;
        if (existing.timer !== undefined) clearTimeout(existing.timer);
        existing.timer = undefined;
        return existing.loaded;
      }
      const entry: Entry = {
        holders: 1,
        url: undefined,
        timer: undefined,
        loaded: runResult(client.image(server, url)).then((result) => {
          if (Result.isFailure(result)) return undefined;
          // Released before it arrived: nothing will show it.
          if (entries.get(url) !== entry) return undefined;
          entry.url = URL.createObjectURL(result.success);
          return entry.url;
        }),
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

/** Every `Img` below loads from `server` with its token in a header. */
export function ServerImages(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly children: ReactNode;
}) {
  const { client, server } = props;
  const source = useMemo(() => serverImages(client, server), [client, server]);
  return <ImageSourceContext.Provider value={source}>{props.children}</ImageSourceContext.Provider>;
}
