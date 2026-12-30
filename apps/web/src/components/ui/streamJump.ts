/** Having the server go on elsewhere in a stream that it converts, when the player jumps. */
import type {
  FragmentLoaderConstructor,
  FragmentLoaderContext,
  HlsConfig,
  Loader,
  LoaderCallbacks,
  LoaderConfiguration,
  LoaderContext,
} from "hls.js";

type Piece = Pick<FragmentLoaderContext["frag"], "sn" | "start" | "duration">;

/** Into the piece rather than at its edge, which belongs to the one before as well. */
const intoPieceSeconds = 0.5;

/**
 * Follows which piece the server makes next. It makes them in order, some ahead of the player. Asked
 * for another one it takes over two seconds to go there, and one that it made before a jump back it
 * never sends again. Opened anew at that place, the same stream goes on there in a fraction of that,
 * under the same addresses.
 */
export const StreamJump = {
  make: (startSeconds: number) => {
    let last: number | undefined;
    return {
      /** Where to open the stream anew before `piece` is asked for, if it does not come next. */
      before: ({ sn, start, duration }: Piece): number | undefined => {
        if (typeof sn !== "number") return undefined;
        const comesNext =
          last === undefined
            ? start <= startSeconds && startSeconds < start + duration
            : sn === last || sn === last + 1;
        last = sn;
        return comesNext ? undefined : start + Math.min(intoPieceSeconds, duration / 2);
      },
    };
  },

  /** The address that opens the stream at `url` anew at `seconds`. */
  url: (url: string, seconds: number) => {
    const there = new URL(url);
    there.searchParams.set("offset", String(seconds));
    return there.href;
  },
} as const;

/**
 * Opens the stream at `url` anew. The server knows no pieces until its playlist is read: it answers
 * that once the first ones are there.
 */
async function reopen(url: string, signal: AbortSignal) {
  const request = { signal, credentials: "omit" } as const;
  const master = await (await fetch(url, request)).text();
  const playlist = master.split("\n").find((line) => line !== "" && !line.startsWith("#"));
  // Without a list of qualities it was the playlist itself.
  if (playlist === undefined || !master.includes("#EXT-X-STREAM-INF")) return;
  await (await fetch(new URL(playlist.trim(), url), request)).text();
}

/** hls.js's own `Base` loader for pieces, which first has the server go to where they are. */
export function jumpingLoader(
  Base: new (config: HlsConfig) => Loader<LoaderContext>,
  stream: { readonly url: string; readonly startSeconds: number },
): FragmentLoaderConstructor {
  const jump = StreamJump.make(stream.startSeconds);
  return class implements Loader<FragmentLoaderContext> {
    readonly #base: Loader<LoaderContext>;
    readonly #opening = new AbortController();
    context: FragmentLoaderContext | null = null;

    constructor(config: HlsConfig) {
      this.#base = new Base(config);
    }

    get stats() {
      return this.#base.stats;
    }

    load(
      context: FragmentLoaderContext,
      config: LoaderConfiguration,
      callbacks: LoaderCallbacks<FragmentLoaderContext>,
    ) {
      this.context = context;
      const load = () => {
        if (this.#opening.signal.aborted) return;
        this.#base.load(context, config, {
          onSuccess: (response, stats, _, details) =>
            callbacks.onSuccess(response, stats, context, details),
          onError: (error, _, details, stats) => callbacks.onError(error, context, details, stats),
          onTimeout: (stats, _, details) => callbacks.onTimeout(stats, context, details),
          onAbort: (stats, _, details) => callbacks.onAbort?.(stats, context, details),
        });
      };
      const at = jump.before(context.frag);
      if (at === undefined) return load();
      // Refused or not, the piece is asked for: its own answer says what is wrong.
      reopen(StreamJump.url(stream.url, at), this.#opening.signal).then(load, load);
    }

    abort() {
      this.#opening.abort();
      this.#base.abort();
    }

    destroy() {
      this.#opening.abort();
      this.#base.destroy();
      this.context = null;
    }

    getCacheAge() {
      return this.#base.getCacheAge?.() ?? null;
    }

    getResponseHeader(name: string) {
      return this.#base.getResponseHeader?.(name) ?? null;
    }
  };
}
