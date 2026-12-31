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
import { PieceTime } from "./pieceTime";

type Piece = { readonly sn: number; readonly start: number; readonly duration: number };

/** Into the piece rather than at its edge, which belongs to the one before as well. */
const intoPieceSeconds = 0.5;

/**
 * Follows which piece the server makes next. It makes them in order, some ahead of the player. Asked
 * for another one it takes over two seconds to go there, and one that it made before a jump back it
 * never sends again. Opened anew at a moment, the same stream goes on there in a fraction of that,
 * with the piece that has this moment in it.
 *
 * The server and hls.js can number that piece differently. Video that is kept as it is can only be
 * cut where the film allows, so pieces are longer than the playlist says, and hls.js moves its list
 * along with what it has seen.
 */
export const StreamJump = {
  make: (startSeconds: number) => {
    /** The piece asked for last, and by how much its number is above the server's. */
    let last: { readonly sn: number; readonly above: number } | undefined;
    let isUntouched = true;
    return {
      /** The server's number for `piece`, or undefined if it has to be opened anew for it. */
      numberOf: ({ sn, start, duration }: Piece): number | undefined => {
        if (isUntouched && start <= startSeconds && startSeconds < start + duration)
          last = { sn, above: 0 };
        isUntouched = false;
        if (last !== undefined && sn !== last.sn && sn !== last.sn + 1) last = undefined;
        if (last === undefined) return undefined;
        last = { sn, above: last.above };
        return sn - last.above;
      },
      /** The server was opened anew for piece `sn`, which has the number `serverSn` there. */
      opened: (sn: number, serverSn: number) => {
        last = { sn, above: sn - serverSn };
      },
    };
  },

  /** The moment to open the stream at for `piece`: the one the viewer wants to see, if it is in it. */
  moment: ({ start, duration }: Piece, wantedSeconds: number) =>
    start <= wantedSeconds && wantedSeconds < start + duration
      ? wantedSeconds
      : start + Math.min(intoPieceSeconds, duration / 2),

  /** The address that opens the stream at `url` anew at `seconds`. */
  url: (url: string, seconds: number) => {
    const there = new URL(url);
    there.searchParams.set("offset", String(seconds));
    return there.href;
  },

  /** The number of the piece with `seconds` in it, by the server's `playlist`. */
  numberAt: (playlist: string, seconds: number): number | undefined => {
    let sn = Number(/^#EXT-X-MEDIA-SEQUENCE:(\d+)/m.exec(playlist)?.[1] ?? 0);
    let end = 0;
    for (const [, duration] of playlist.matchAll(/^#EXTINF:([\d.]+)/gm)) {
      end += Number(duration);
      if (seconds < end) return sn;
      sn += 1;
    }
    return undefined;
  },

  /** The address of the server's piece `serverSn`, by that of piece `sn`; undefined if it is not in there. */
  addressOf: (url: string, sn: number, serverSn: number): string | undefined => {
    if (sn === serverSn) return url;
    const there = new URL(url);
    const [, folder, digits, ending] = /^(.*\/)(\d+)(\.\w+)$/.exec(there.pathname) ?? [];
    if (digits === undefined || Number(digits) !== sn) return undefined;
    there.pathname = `${folder}${String(serverSn).padStart(digits.length, "0")}${ending}`;
    return there.href;
  },
} as const;

/**
 * Opens the stream at `url` anew, and returns its playlist. The server knows no pieces until that is
 * read: it answers once the first ones are there.
 */
async function reopen(url: string, signal: AbortSignal): Promise<string> {
  const request = { signal, credentials: "omit" } as const;
  const master = await (await fetch(url, request)).text();
  const playlist = master.split("\n").find((line) => line !== "" && !line.startsWith("#"));
  // Without a list of qualities it was the playlist itself.
  if (playlist === undefined || !master.includes("#EXT-X-STREAM-INF")) return master;
  return (await fetch(new URL(playlist.trim(), url), request)).text();
}

/** Has the server decide anew how it makes the stream at `url`, without which it sends nothing. */
const decide = (url: string, signal: AbortSignal) => {
  const decision = new URL(url);
  decision.pathname = decision.pathname.replace(/[^/]*$/, "decision");
  return fetch(decision, { signal, credentials: "omit" });
};

/** A server that takes longer to say whether it is there is not. */
const hiddenMs = 3_000;

/**
 * Plex answers 404 for a piece of a stream that it no longer has, without the header that lets a
 * page read it. The browser reports that like a network that is gone.
 */
export const HiddenAnswer = {
  /** What a piece's failure says when the server did answer. */
  text: "The server's answer is hidden",

  /** Whether the server answers at `url`, but not so that a page may read it. */
  is: async (url: string, signal: AbortSignal): Promise<boolean> => {
    const asking = new AbortController();
    const stop = () => asking.abort();
    const timer = setTimeout(stop, hiddenMs);
    signal.addEventListener("abort", stop);
    const answers = (mode: RequestMode) =>
      fetch(url, { mode, signal: asking.signal, credentials: "omit", cache: "no-store" }).then(
        () => true,
        () => false,
      );
    // What can be read now was only lost on its way.
    const isHidden = !(await answers("cors")) && (await answers("no-cors"));
    clearTimeout(timer);
    signal.removeEventListener("abort", stop);
    // The answer is enough. A piece is not to be loaded for it.
    stop();
    return isHidden;
  },
} as const;

/**
 * hls.js's own `Base` loader for pieces, which first has the server go to where they are, and then
 * says where each one really starts. hls.js takes the playlist's word for it, which is wrong for
 * video that is kept as it is. After a start in the middle its clock would be seconds off, and with
 * it the captions, the place that is saved and everybody else in a room.
 */
export function jumpingLoader(
  Base: new (config: HlsConfig) => Loader<LoaderContext>,
  stream: {
    readonly url: string;
    readonly startSeconds: number;
    /** The moment in the film that the player is at, or wants to be. */
    readonly wantedSeconds: () => number;
    /** Whether the server has forgotten the stream, and has to make it anew under the same name. */
    readonly renewal: { isDue: boolean };
  },
): FragmentLoaderConstructor {
  const jump = StreamJump.make(stream.startSeconds);
  /** What an MP4 stream sends ahead of its pieces. */
  let opening: ArrayBuffer | undefined;
  const place = ({ frag }: FragmentLoaderContext, data: unknown) => {
    if (!(data instanceof ArrayBuffer)) return;
    if (frag.sn === "initSegment") {
      opening = data;
      return;
    }
    const start = PieceTime.of(data, opening);
    if (start !== undefined) frag.setStart(Math.max(start, 0));
  };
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
      const load = (url: string) => {
        if (this.#opening.signal.aborted) return;
        this.#base.load({ ...context, url }, config, {
          onSuccess: (response, stats, _, details) => {
            stream.renewal.isDue = false;
            place(context, response.data);
            callbacks.onSuccess(response, stats, context, details);
          },
          onError: (error, _, details, stats) => {
            if (error.code !== 0) return callbacks.onError(error, context, details, stats);
            const { signal } = this.#opening;
            void HiddenAnswer.is(url, signal).then((isHidden) => {
              if (signal.aborted) return;
              const text = isHidden ? HiddenAnswer.text : error.text;
              callbacks.onError({ ...error, text }, context, details, stats);
            });
          },
          onTimeout: (stats, _, details) => callbacks.onTimeout(stats, context, details),
          onAbort: (stats, _, details) => callbacks.onAbort?.(stats, context, details),
        });
      };
      const { sn, start, duration } = context.frag;
      if (sn === "initSegment") return load(context.url);
      const piece = { sn, start, duration };
      const isAnew = stream.renewal.isDue;
      const follows = isAnew ? undefined : jump.numberOf(piece);
      if (follows !== undefined)
        return load(StreamJump.addressOf(context.url, sn, follows) ?? context.url);
      const moment = StreamJump.moment(piece, stream.wantedSeconds());
      const { signal } = this.#opening;
      const there = StreamJump.url(stream.url, moment);
      const opened = isAnew
        ? decide(there, signal).then(() => reopen(there, signal))
        : reopen(there, signal);
      opened.then(
        (playlist) => {
          if (signal.aborted) return;
          const serverSn = StreamJump.numberAt(playlist, moment) ?? sn;
          const url = StreamJump.addressOf(context.url, sn, serverSn);
          jump.opened(sn, url === undefined ? sn : serverSn);
          load(url ?? context.url);
        },
        // The piece is asked for all the same: its own answer says what is wrong.
        () => load(context.url),
      );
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
