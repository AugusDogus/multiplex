/** What a server tells its owner: who plays what right now, and who has played what. Only looks. */
import { Effect, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { Format } from "./format";
import { Lenient } from "./lenient";
import { PlexCount, PlexTotal } from "./library";
import { pms, query } from "./pms";

/** A title as a list of plays shows it, which can be one that the server no longer has. */
export const PlayedTitle = S.Struct({
  /** Opens its page. A deleted one has none. */
  ratingKey: S.optionalKey(S.String),
  type: S.String,
  /** What it goes by: an episode by its show. */
  name: S.String,
  /** Which episode it is, or who a song is by. */
  line: S.optionalKey(S.String),
  picture: S.optionalKey(S.String),
});
export type PlayedTitle = typeof PlayedTitle.Type;

/** Somebody the server knows, by its own number for them. */
export const Viewer = S.Struct({ id: S.Finite, name: S.String });
export type Viewer = typeof Viewer.Type;
/** What every server calls its owner. */
export const ownerId = 1;

/** One viewing that counted. */
export const Play = S.Struct({
  id: S.String,
  title: PlayedTitle,
  viewer: S.Finite,
  /** In seconds, as Plex counts time. */
  at: S.Finite,
  /** The show of an episode, which its plays count for. */
  show: S.optionalKey(PlayedTitle),
});
export type Play = typeof Play.Type;

export const PlayPage = S.Struct({
  plays: S.Array(Play),
  /** Whether nothing comes after these. */
  isLast: S.Boolean,
});
export type PlayPage = typeof PlayPage.Type;

export const TopTitle = S.Struct({
  title: PlayedTitle,
  plays: S.Finite,
  /** Whoever watched it, the most first. */
  by: S.Array(S.Struct({ viewer: S.Finite, plays: S.Finite })),
});
export type TopTitle = typeof TopTitle.Type;
export const TopPlayed = S.Struct({ movies: S.Array(TopTitle), shows: S.Array(TopTitle) });
export type TopPlayed = typeof TopPlayed.Type;

/** Whom and which library a history is about; everybody and everything without them. */
export type PlayFilter = {
  readonly viewer?: number | undefined;
  readonly sectionKey?: string | undefined;
};

/** Somebody who plays something right now. */
export type Playing = {
  readonly id: string;
  readonly title: PlayedTitle;
  readonly viewer: Viewer;
  /** The device, and the app on it. */
  readonly device: readonly string[];
  readonly isPaused: boolean;
  /** In milliseconds. Live TV has no length. */
  readonly offset: number;
  readonly duration: number | undefined;
  /** What the server makes anew for them. Nothing: they get the file as it is. */
  readonly converts: readonly ("video" | "audio")[];
  readonly kbps: number | undefined;
};

const text = S.optionalKey(S.String);
const titleFields = {
  ratingKey: text,
  key: text,
  type: S.String,
  title: S.String,
  thumb: text,
  parentThumb: text,
  parentTitle: text,
  grandparentKey: text,
  grandparentTitle: text,
  grandparentThumb: text,
  originalTitle: text,
  index: S.optionalKey(S.Int),
  parentIndex: S.optionalKey(S.Int),
} as const;
const RawTitle = S.Struct(titleFields);
type RawTitle = typeof RawTitle.Type;

const decodePlay = Lenient.decoder(
  S.Struct({
    ...titleFields,
    historyKey: S.String,
    viewedAt: S.Finite,
    accountID: S.Finite,
  }),
);
const decodeSession = Lenient.decoder(
  S.Struct({
    ...titleFields,
    sessionKey: text,
    viewOffset: S.optionalKey(PlexCount),
    duration: S.optionalKey(PlexCount),
    User: S.Struct({ id: PlexCount, title: S.String }),
    Player: S.Struct({ title: text, product: text, platform: text, state: text }),
    Session: S.optionalKey(S.Struct({ id: text, bandwidth: S.optionalKey(PlexCount) })),
    TranscodeSession: S.optionalKey(S.Struct({ videoDecision: text, audioDecision: text })),
  }),
);
const decodeViewer = Lenient.decoder(Viewer);

const Rows = S.Struct({
  MediaContainer: S.Struct({
    Metadata: S.optionalKey(S.Array(S.Unknown)),
    totalSize: PlexTotal,
  }),
});
const Accounts = S.Struct({
  MediaContainer: S.Struct({ Account: S.optionalKey(S.Array(S.Unknown)) }),
});

const present = (parts: readonly (string | undefined)[]) =>
  parts.filter((part): part is string => part !== undefined && part !== "");

function titleOf(raw: RawTitle): PlayedTitle {
  const isEpisode = raw.type === "episode";
  const line = isEpisode
    ? present([
        raw.parentIndex === undefined || raw.index === undefined
          ? undefined
          : Format.episodeCode(raw.parentIndex, raw.index),
        raw.grandparentTitle === undefined ? undefined : raw.title,
      ])
    : raw.type === "track"
      ? present([raw.originalTitle ?? raw.grandparentTitle, raw.parentTitle])
      : [];
  const picture = isEpisode
    ? (raw.grandparentThumb ?? raw.parentThumb ?? raw.thumb)
    : (raw.thumb ?? raw.parentThumb ?? raw.grandparentThumb);
  return {
    // What is broadcast has a number too, which opens nothing.
    ...(raw.ratingKey === undefined || raw.key?.startsWith("/livetv/") === true
      ? {}
      : { ratingKey: raw.ratingKey }),
    type: raw.type,
    name: (isEpisode ? raw.grandparentTitle : undefined) ?? raw.title,
    ...(line.length === 0 ? {} : { line: line.join(" · ") }),
    ...(picture === undefined ? {} : { picture }),
  };
}

function showOf(raw: RawTitle): PlayedTitle | undefined {
  if (raw.type !== "episode" || raw.grandparentTitle === undefined) return undefined;
  const ratingKey = /^\/library\/metadata\/(\d+)$/.exec(raw.grandparentKey ?? "")?.[1];
  return {
    ...(ratingKey === undefined ? {} : { ratingKey }),
    type: "show",
    name: raw.grandparentTitle,
    ...(raw.grandparentThumb === undefined ? {} : { picture: raw.grandparentThumb }),
  };
}

const playsIn = (rows: readonly unknown[] = []): readonly Play[] =>
  Lenient.each(decodePlay, rows).map((raw) => {
    const show = showOf(raw);
    return {
      id: raw.historyKey,
      title: titleOf(raw),
      viewer: raw.accountID,
      at: raw.viewedAt,
      ...(show === undefined ? {} : { show }),
    };
  });

export const historyPageSize = 60;
/** Enough at once for a whole year of most servers. */
const countedAtOnce = 1000;
/** Nobody reads further down a list of what was watched most. */
const longestTop = 100;

function rank(plays: readonly Play[], of: (play: Play) => PlayedTitle | undefined) {
  const found = new Map<string, { title: PlayedTitle; plays: number; by: Map<number, number> }>();
  for (const play of plays) {
    const title = of(play);
    if (title === undefined) continue;
    const key = title.ratingKey ?? `deleted ${title.name}`;
    const entry = found.get(key) ?? { title, plays: 0, by: new Map<number, number>() };
    entry.plays += 1;
    entry.by.set(play.viewer, (entry.by.get(play.viewer) ?? 0) + 1);
    found.set(key, entry);
  }
  // Those watched as often stay in the order of the history: what was on last comes first.
  return [...found.values()]
    .toSorted((a, b) => b.plays - a.plays)
    .slice(0, longestTop)
    .map(({ title, plays: count, by }): TopTitle => ({
      title,
      plays: count,
      by: [...by]
        .map(([viewer, times]) => ({ viewer, plays: times }))
        .toSorted((a, b) => b.plays - a.plays),
    }));
}

export const Activity = {
  /** `GET /status/sessions`, which only the owner may ask. */
  playing: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "List what is playing", "/status/sessions", Rows).pipe(
      Effect.map(({ MediaContainer }) =>
        Lenient.each(decodeSession, MediaContainer.Metadata)
          .map((raw, index): Playing => {
            const { Player, Session, TranscodeSession: made } = raw;
            return {
              id: raw.sessionKey ?? Session?.id ?? String(index),
              title: titleOf(raw),
              viewer: { id: raw.User.id, name: raw.User.title },
              device: [...new Set(present([Player.title, Player.product ?? Player.platform]))],
              isPaused: Player.state === "paused",
              offset: raw.viewOffset ?? 0,
              duration: raw.duration,
              converts: [
                ...(made?.videoDecision === "transcode" ? ["video" as const] : []),
                ...(made?.audioDecision === "transcode" ? ["audio" as const] : []),
              ],
              kbps: Session?.bandwidth,
            };
          })
          // In the order they began, so that nobody changes places.
          .toSorted((a, b) => Number(a.id) - Number(b.id)),
      ),
    ),

  /** `GET /accounts`: everybody the server knows, by name. Only the owner may ask. */
  viewers: (ctx: PlexContext, server: VerifiedServer) =>
    pms(ctx, server, "List who uses the server", "/accounts", Accounts).pipe(
      Effect.map(({ MediaContainer }) =>
        Lenient.each(decodeViewer, MediaContainer.Account)
          .filter(({ name }) => name !== "")
          .toSorted((a, b) => a.name.localeCompare(b.name)),
      ),
    ),

  /** `GET /status/sessions/history/all`, the newest first. Anyone but the owner gets their own. */
  history: (
    ctx: PlexContext,
    server: VerifiedServer,
    options: PlayFilter & {
      readonly start: number;
      readonly size: number;
      /** Nothing before this, in seconds. */
      readonly since?: number;
    },
  ) => {
    const { start, size, viewer, sectionKey, since } = options;
    const path = `/status/sessions/history/all?${query({
      sort: "viewedAt:desc",
      "X-Plex-Container-Start": start,
      "X-Plex-Container-Size": size,
      ...(viewer === undefined ? {} : { accountID: viewer }),
      ...(sectionKey === undefined ? {} : { librarySectionID: sectionKey }),
      ...(since === undefined ? {} : { "viewedAt>": since }),
    })}`;
    return pms(ctx, server, "List what was played", path, Rows).pipe(
      Effect.map(({ MediaContainer: { Metadata = [], totalSize } }) => ({
        plays: playsIn(Metadata),
        isLast: Metadata.length < size,
        total: totalSize ?? start + Metadata.length,
      })),
    );
  },

  /**
   * What was watched most in the last `days`, counted from the history. A title that was only
   * marked as watched is not in there, so it does not count.
   */
  top: (ctx: PlexContext, server: VerifiedServer, days: number) =>
    Effect.gen(function* () {
      const since = Math.floor(Date.now() / 1000) - days * 86_400;
      const page = (start: number) =>
        Activity.history(ctx, server, { start, size: countedAtOnce, since });
      const first = yield* page(0);
      const starts = Array.from(
        { length: Math.ceil(first.total / countedAtOnce) - 1 },
        (_, index) => (index + 1) * countedAtOnce,
      );
      const rest = yield* Effect.forEach(starts, page, { concurrency: 3 });
      return Activity.ranked([first, ...rest].flatMap(({ plays }) => plays));
    }),

  ranked: (plays: readonly Play[]): TopPlayed => {
    // Something played meanwhile moves the others on, and one of them comes twice.
    const once = [...new Map(plays.map((play) => [play.id, play])).values()];
    return {
      movies: rank(once, ({ title }) => (title.type === "movie" ? title : undefined)),
      shows: rank(once, ({ show }) => show),
    };
  },

  /**
   * `first`, the latest of the history, with what was read further down before. Plays that were
   * added since move that on. If they fill more than a page there is a hole, so it goes.
   */
  joined: (first: PlayPage, read: PlayPage | undefined): PlayPage => {
    const last = first.plays.at(-1);
    if (read === undefined || last === undefined) return first;
    const known = new Set(first.plays.map(({ id }) => id));
    if (!read.plays.some(({ id }) => known.has(id))) return first;
    return {
      plays: [
        ...first.plays,
        ...read.plays.filter(({ id, at }) => !known.has(id) && at <= last.at),
      ],
      isLast: read.isLast,
    };
  },
} as const;
