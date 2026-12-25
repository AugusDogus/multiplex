import { Effect, Result, Schema as S } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { Format } from "./format";
import type { Channel } from "./library";
import { pms } from "./pms";

/** The DVR guide: what each channel airs and when, for the Live TV grid. */
const Airing = S.Struct({
  beginsAt: S.optionalKey(S.Finite),
  endsAt: S.optionalKey(S.Finite),
  channelIdentifier: S.optionalKey(S.String),
  channelVcn: S.optionalKey(S.String),
});
const decodeProgram = S.decodeUnknownResult(
  S.Struct({
    title: S.String,
    grandparentTitle: S.optionalKey(S.String),
    parentIndex: S.optionalKey(S.Int),
    index: S.optionalKey(S.Int),
    summary: S.optionalKey(S.String),
    Media: S.optionalKey(S.Array(Airing)),
  }),
);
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
export type ChannelGuide = { readonly channel: Channel; readonly programs: readonly Program[] };

/** What the grid shows: four hours from the half hour under way. */
export type GuideWindow = { readonly startMs: number; readonly endMs: number };
const halfHourMs = 30 * 60_000;
const hourMs = 2 * halfHourMs;

/** Plex EPG identifiers look like `tv.plex.providers.epg.xmltv:73`; the colon stays literal. */
const epgIdentifier = /^[A-Za-z0-9._:-]+$/;
const pad = (n: number) => String(n).padStart(2, "0");
const dayOf = (ms: number) => {
  const date = new Date(ms);
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}`;
};

function programsOf(raw: readonly unknown[], channel: Channel): readonly Program[] {
  const seen = new Set<number>();
  return raw
    .flatMap((entry): readonly Program[] => {
      const decoded = decodeProgram(entry);
      if (Result.isFailure(decoded)) return [];
      const program = decoded.success;
      return (program.Media ?? []).flatMap((airing) => {
        // A grid key already limits the answer to this channel; without one it lists them all.
        const elsewhere =
          channel.gridKey === undefined &&
          airing.channelIdentifier !== undefined &&
          airing.channelIdentifier !== channel.id &&
          airing.channelIdentifier !== channel.tuning?.channelIdentifier &&
          (channel.vcn === undefined || airing.channelVcn !== channel.vcn);
        if (elsewhere || airing.beginsAt === undefined || airing.endsAt === undefined) return [];
        return [
          {
            title: program.grandparentTitle ?? program.title,
            episode: program.grandparentTitle === undefined ? undefined : program.title,
            code:
              program.parentIndex === undefined || program.index === undefined
                ? undefined
                : Format.episodeCode(program.parentIndex, program.index),
            summary: program.summary,
            beginsAtMs: airing.beginsAt * 1000,
            endsAtMs: airing.endsAt * 1000,
          },
        ];
      });
    })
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

  /** Where a program sits, as fractions of the window; `undefined` when none of it shows. */
  place: (window: GuideWindow, program: Pick<Program, "beginsAtMs" | "endsAtMs">) => {
    const from = Math.max(program.beginsAtMs, window.startMs);
    const to = Math.min(program.endsAtMs, window.endMs);
    if (to <= from) return undefined;
    const length = window.endMs - window.startMs;
    return { start: (from - window.startMs) / length, width: (to - from) / length };
  },

  /**
   * Each channel's programs in the window. A channel whose guide cannot be read is listed with
   * none, so one bad lineup never hides the rest; only when every channel fails does this fail.
   */
  load: (
    ctx: PlexContext,
    server: VerifiedServer,
    channels: readonly Channel[],
    window: GuideWindow,
  ) => {
    const days = Array.from(new Set([dayOf(window.startMs), dayOf(window.endMs - 1)]));
    const one = (channel: Channel) =>
      Effect.forEach(days, (date) => {
        const params = new URLSearchParams({ date });
        if (channel.gridKey !== undefined) params.set("channelGridKey", channel.gridKey);
        return pms(
          ctx,
          server,
          `Load the guide for ${channel.title}`,
          `/${channel.epgIdentifier}/grid?${params}`,
          Listing,
        );
      }).pipe(
        Effect.map((pages): ChannelGuide => ({
          channel,
          programs: programsOf(
            pages.flatMap((page) => page.MediaContainer.Metadata ?? []),
            channel,
          ).filter((program) => Guide.place(window, program) !== undefined),
        })),
      );
    const readable = channels.filter((channel) => epgIdentifier.test(channel.epgIdentifier));
    return Effect.forEach(readable, (channel) => Effect.result(one(channel)), {
      concurrency: 4,
    }).pipe(
      Effect.flatMap((results) => {
        const failure = results.find(Result.isFailure);
        if (failure !== undefined && results.every(Result.isFailure))
          return Effect.fail(failure.failure);
        return Effect.succeed(
          results.flatMap((result, index): readonly ChannelGuide[] => {
            const channel = readable[index];
            if (Result.isSuccess(result)) return [result.success];
            return channel === undefined ? [] : [{ channel, programs: [] }];
          }),
        );
      }),
    );
  },
} as const;
