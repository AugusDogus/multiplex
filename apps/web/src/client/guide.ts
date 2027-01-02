import { Effect, Result, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { Format } from "./format";
import { Lenient } from "./lenient";
import type { Channel } from "./library";
import { pms, pmsVoid } from "./pms";

/** The DVR guide: what each channel airs and when, for the Live TV grid. */
const Airing = S.Struct({
  beginsAt: S.optionalKey(S.Finite),
  endsAt: S.optionalKey(S.Finite),
  channelIdentifier: S.optionalKey(S.String),
  channelVcn: S.optionalKey(S.String),
});
/** A listing longer than this fills a channel without a guide; it is not a program. */
const longestProgramMs = 24 * 60 * 60_000;
const Listed = S.Struct({
  title: S.String,
  grandparentTitle: S.optionalKey(S.String),
  parentIndex: S.optionalKey(S.Int),
  index: S.optionalKey(S.Int),
  summary: S.optionalKey(S.String),
  Media: S.optionalKey(S.Array(Airing)),
});
type Listed = typeof Listed.Type;
const decodeProgram = Lenient.decoder(Listed);
const Listing = S.Struct({
  MediaContainer: S.Struct({ Metadata: S.optionalKey(S.Array(S.Unknown)) }),
});

export type Program = {
  readonly title: string;
  /** The episode, when the title is its show. */
  readonly episode: string | undefined;
  readonly code: string | undefined;
  readonly summary: string | undefined;
  readonly beginsAtMs: number;
  readonly endsAtMs: number;
};
/** The same as it is kept over a reload. */
export const KeptProgram: S.Codec<Program, unknown> = S.Struct({
  title: S.String,
  episode: S.UndefinedOr(S.String).pipe(S.withDecodingDefaultKey(Effect.succeed(undefined))),
  code: S.UndefinedOr(S.String).pipe(S.withDecodingDefaultKey(Effect.succeed(undefined))),
  summary: S.UndefinedOr(S.String).pipe(S.withDecodingDefaultKey(Effect.succeed(undefined))),
  beginsAtMs: S.Finite,
  endsAtMs: S.Finite,
});
export type ChannelGuide = { readonly channel: Channel; readonly programs: readonly Program[] };

/** What the grid shows: four hours from the half hour under way. */
export type GuideWindow = { readonly startMs: number; readonly endMs: number };
const halfHourMs = 30 * 60_000;
const hourMs = 2 * halfHourMs;

/** Plex EPG identifiers look like `tv.plex.providers.epg.xmltv:73`; the colon stays literal. */
const epgIdentifier = /^[A-Za-z0-9._:-]+$/;

/** Every name a server uses for `channel` in its listings. */
const namesOf = (channel: Channel) =>
  new Set(
    [channel.id, channel.gridKey, channel.tuning?.channelIdentifier].filter(
      (name) => name !== undefined,
    ),
  );

/** Each channel's programs out of one guide's listings, in order and without repeats. */
function programsOf(listed: readonly Listed[], channel: Channel): readonly Program[] {
  const names = namesOf(channel);
  const seen = new Set<number>();
  return listed
    .flatMap((program): readonly Program[] =>
      (program.Media ?? []).flatMap((airing) => {
        const here =
          (airing.channelIdentifier !== undefined && names.has(airing.channelIdentifier)) ||
          (channel.vcn !== undefined && airing.channelVcn === channel.vcn);
        const { beginsAt, endsAt } = airing;
        if (!here || beginsAt === undefined || endsAt === undefined || endsAt <= beginsAt)
          return [];
        return [
          {
            title: program.grandparentTitle ?? program.title,
            episode: program.grandparentTitle === undefined ? undefined : program.title,
            code:
              program.parentIndex === undefined || program.index === undefined
                ? undefined
                : Format.episodeCode(program.parentIndex, program.index),
            summary: program.summary,
            beginsAtMs: beginsAt * 1000,
            endsAtMs: endsAt * 1000,
          },
        ];
      }),
    )
    .toSorted((a, b) => a.beginsAtMs - b.beginsAtMs)
    .filter((program) => {
      const again = seen.has(program.beginsAtMs);
      seen.add(program.beginsAtMs);
      return !again;
    });
}

export const Guide = {
  window: (nowMs: number): GuideWindow => {
    const startMs = Math.floor(nowMs / halfHourMs) * halfHourMs;
    return { startMs, endMs: startMs + 4 * hourMs };
  },

  /** Hour marks across the window. */
  slots: (window: GuideWindow): readonly number[] =>
    Array.from(
      { length: Math.round((window.endMs - window.startMs) / hourMs) },
      (_, index) => window.startMs + index * hourMs,
    ),

  /** Whether nothing is known of any channel. */
  isEmpty: (guides: readonly ChannelGuide[]) =>
    guides.length > 0 && guides.every(({ programs }) => programs.length === 0),

  /** Where a program sits, as fractions of the window; `undefined` when none of it shows. */
  place: (window: GuideWindow, program: Pick<Program, "beginsAtMs" | "endsAtMs">) => {
    const from = Math.max(program.beginsAtMs, window.startMs);
    const to = Math.min(program.endsAtMs, window.endMs);
    if (to <= from) return undefined;
    const length = window.endMs - window.startMs;
    return { start: (from - window.startMs) / length, width: (to - from) / length };
  },

  /** What is on at `atMs`. */
  airing: (programs: readonly Program[], atMs: number) =>
    programs.find((program) => program.beginsAtMs <= atMs && atMs < program.endsAtMs),

  /** How far along a program is; `undefined` when its listing is no real program. */
  progress: (program: Program, atMs: number) => {
    const length = program.endsAtMs - program.beginsAtMs;
    if (length > longestProgramMs) return undefined;
    return { fraction: (atMs - program.beginsAtMs) / length, leftMs: program.endsAtMs - atMs };
  },

  /**
   * `fresh`, with the programs that ended inside the window and that it leaves out: Plex drops a
   * program from its guide once it is over, though its half hour is still on screen.
   */
  refreshed: (
    known: readonly ChannelGuide[],
    fresh: readonly ChannelGuide[],
    window: GuideWindow,
    nowMs: number,
  ): readonly ChannelGuide[] =>
    fresh.map((guide) => {
      const before = known.find((old) => old.channel.id === guide.channel.id)?.programs ?? [];
      const ended = before.filter(
        (old) =>
          old.endsAtMs <= nowMs &&
          old.endsAtMs > window.startMs &&
          !guide.programs.some(
            (program) => program.beginsAtMs < old.endsAtMs && program.endsAtMs > old.beginsAtMs,
          ),
      );
      return ended.length === 0 ? guide : { ...guide, programs: [...ended, ...guide.programs] };
    }),

  /** The recorders whose guide these channels are in. A channel without a tuner names none. */
  recorders: (channels: readonly Channel[]): readonly string[] => [
    ...new Set(channels.flatMap(({ tuning }) => (tuning === undefined ? [] : [tuning.dvrKey]))),
  ],

  /** Asks the server to fetch its listings again, which goes on after it has answered. */
  reload: (ctx: PlexContext, server: VerifiedServer, channels: readonly Channel[]) =>
    Effect.forEach(
      Guide.recorders(channels),
      (dvr) =>
        pmsVoid(
          ctx,
          server,
          "Refresh the TV guide",
          `/livetv/dvrs/${encodeURIComponent(dvr)}/reloadGuide`,
          "POST",
        ),
      { discard: true },
    ),

  /**
   * Each channel's programs in the window. Asked for by time: a guide's `date` is a day in UTC,
   * which is tomorrow already for an evening in America. A guide that cannot be read leaves its
   * channels listed with none, so one bad DVR never hides another; only when all fail does this.
   */
  load: (
    ctx: PlexContext,
    server: VerifiedServer,
    channels: readonly Channel[],
    window: GuideWindow,
  ) => {
    const guides = [...new Set(channels.map((channel) => channel.epgIdentifier))].filter(
      (guide) => guide !== undefined && epgIdentifier.test(guide),
    );
    const params = new URLSearchParams({
      type: "1,4",
      "beginsAt<": String(Math.floor(window.endMs / 1000)),
      "endsAt>": String(Math.floor(window.startMs / 1000)),
    });
    return Effect.forEach(
      guides,
      (guide) =>
        Effect.result(pms(ctx, server, "Load the TV guide", `/${guide}/grid?${params}`, Listing)),
      { concurrency: 4 },
    ).pipe(
      Effect.flatMap((results) => {
        const failure = results.find(Result.isFailure);
        if (failure !== undefined && results.every(Result.isFailure))
          return Effect.fail(failure.failure);
        const listed = new Map(
          results.map((result, index) => [
            guides[index],
            // Once for all of its channels: a big guide has thousands of programs.
            Result.isSuccess(result)
              ? Lenient.each(decodeProgram, result.success.MediaContainer.Metadata)
              : [],
          ]),
        );
        return Effect.succeed(
          channels.map((channel): ChannelGuide => ({
            channel,
            programs: programsOf(listed.get(channel.epgIdentifier) ?? [], channel).filter(
              (program) => Guide.place(window, program) !== undefined,
            ),
          })),
        );
      }),
    );
  },
} as const;
