import { Effect, Result } from "effect";
import type { PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { SubtitleUnavailable, UnsafeServerPath } from "./errors";
import { requestText } from "./http";
import type { Stream } from "./library";
import type { TrackDelivery } from "./playback";
import { ServerPath } from "./serverPath";
import { Streams } from "./streams";

/** Text formats this module converts to WebVTT itself, so the video is never transcoded for them. */
export type ClientFormat = "srt" | "ass" | "vtt";

const clientFormats: Readonly<Record<string, ClientFormat>> = {
  srt: "srt",
  subrip: "srt",
  ass: "ass",
  ssa: "ass",
  vtt: "vtt",
  webvtt: "vtt",
};

/**
 * How a chosen subtitle reaches the screen, cheapest first:
 * - `Client`: an external SRT/ASS/VTT file, fetched and rendered as a native `<track>`; zero
 *   transcode.
 * - `Burn`: everything else (embedded text or bitmap, or an external format the client cannot
 *   convert), burned into the picture by the transcoder. PMS over `protocol=hls` offers no
 *   browser-playable subtitle rendition, so burning is the only server path that shows them.
 */
export type SubtitlePlan =
  | { readonly kind: "Off" }
  | {
      readonly kind: "Client";
      readonly stream: Stream;
      readonly key: string;
      readonly format: ClientFormat;
    }
  | { readonly kind: "Burn"; readonly stream: Stream };

type Cue = { readonly startMs: number; readonly endMs: number; readonly text: string };

const pad = (value: number, width: number) => String(value).padStart(width, "0");

function vttTime(ms: number) {
  const total = Math.max(0, Math.round(ms));
  const hours = Math.floor(total / 3_600_000);
  const minutes = Math.floor((total % 3_600_000) / 60_000);
  const seconds = Math.floor((total % 60_000) / 1000);
  return `${pad(hours, 2)}:${pad(minutes, 2)}:${pad(seconds, 2)}.${pad(total % 1000, 3)}`;
}

/** `h:mm:ss` plus a fraction of any precision (`,5` is 500 ms, `.25` centiseconds is 250 ms). */
function clockMs(hours: string, minutes: string, seconds: string, fraction: string) {
  return (
    Number(hours) * 3_600_000 +
    Number(minutes) * 60_000 +
    Number(seconds) * 1000 +
    Number(fraction.slice(0, 3).padEnd(3, "0"))
  );
}

/** Line endings, byte-order mark and stray carriage returns differ between authoring tools. */
const normalize = (text: string) => text.replace(/^\uFEFF/, "").replace(/\r\n?/g, "\n");

/** WebVTT cue text may not contain a bare `-->` and treats `&` and `<` as markup. */
const escapeText = (text: string) =>
  text.replaceAll("&", "&amp;").replaceAll("<", "&lt;").replaceAll(">", "&gt;");

function render(cues: readonly Cue[]) {
  const body = cues
    .toSorted((a, b) => a.startMs - b.startMs)
    .map((cue) => `${vttTime(cue.startMs)} --> ${vttTime(cue.endMs)}\n${cue.text}`);
  return `${["WEBVTT", ...body].join("\n\n")}\n`;
}

const srtTiming =
  /^\s*(\d{1,2}):(\d{1,2}):(\d{1,2})[,.](\d{1,3})\s*-->\s*(\d{1,2}):(\d{1,2}):(\d{1,2})[,.](\d{1,3})/;

/** SRT keeps `<i>`, `<b>`, `<u>` (valid WebVTT); `<font>` and ASS-style `{\an8}` tags are dropped. */
function srtText(line: string) {
  const kept: string[] = [];
  for (const part of line.replace(/\{\\[^}]*\}/g, "").split(/(<\/?[a-zA-Z][^>]*>)/)) {
    const tag = /^<(\/?)([a-zA-Z]+)[^>]*>$/.exec(part);
    if (!tag) kept.push(escapeText(part));
    else if (["i", "b", "u"].includes((tag[2] ?? "").toLowerCase()))
      kept.push(`<${tag[1] ?? ""}${(tag[2] ?? "").toLowerCase()}>`);
  }
  return kept.join("");
}

function srtCues(text: string): readonly Cue[] {
  return normalize(text)
    .split(/\n\s*\n/)
    .flatMap((block) => {
      const lines = block.split("\n");
      const at = lines.findIndex((line) => line.includes("-->"));
      const timing = at < 0 ? null : srtTiming.exec(lines[at] ?? "");
      if (!timing) return [];
      const [, h1 = "0", m1 = "0", s1 = "0", f1 = "0", h2 = "0", m2 = "0", s2 = "0", f2 = "0"] =
        timing;
      const body = lines
        .slice(at + 1)
        .map(srtText)
        .join("\n")
        .trim();
      return body
        ? [{ startMs: clockMs(h1, m1, s1, f1), endMs: clockMs(h2, m2, s2, f2), text: body }]
        : [];
    });
}

/** The SSA v4+ default when a script omits its `Format:` line. */
const defaultAssFormat = [
  "layer",
  "start",
  "end",
  "style",
  "name",
  "marginl",
  "marginr",
  "marginv",
  "effect",
  "text",
];

/** Splits a `Dialogue:` value into `count` fields; the last (Text) keeps any commas it contains. */
function assFields(value: string, count: number) {
  const fields: string[] = [];
  let rest = value;
  for (let i = 0; i < count - 1; i++) {
    const comma = rest.indexOf(",");
    if (comma < 0) return undefined;
    fields.push(rest.slice(0, comma).trim());
    rest = rest.slice(comma + 1);
  }
  fields.push(rest);
  return fields;
}

const assClock = /^(\d+):(\d{1,2}):(\d{1,2})[.:](\d{1,3})$/;
function assMs(value: string | undefined) {
  const match = value === undefined ? null : assClock.exec(value.trim());
  if (!match) return undefined;
  const [, h = "0", m = "0", s = "0", f = "0"] = match;
  return clockMs(h, m, s, f);
}

/** Override blocks (`{\pos(1,2)\i1}`) are styling; `\N` is a hard line break, `\h` a hard space. */
function assText(raw: string) {
  return escapeText(
    raw
      .replace(/\{[^}]*\}/g, "")
      .replace(/\\[Nn]/g, "\n")
      .replaceAll("\\h", " "),
  )
    .split("\n")
    .map((line) => line.trim())
    .filter((line) => line !== "")
    .join("\n");
}

function assCues(text: string): readonly Cue[] {
  const cues: Cue[] = [];
  let inEvents = false;
  let format = defaultAssFormat;
  for (const raw of normalize(text).split("\n")) {
    const line = raw.trim();
    if (line.startsWith("[")) {
      inEvents = line.toLowerCase() === "[events]";
      continue;
    }
    const colon = line.indexOf(":");
    if (!inEvents || colon < 0) continue;
    const kind = line.slice(0, colon).trim().toLowerCase();
    const value = line.slice(colon + 1).trim();
    if (kind === "format") format = value.split(",").map((field) => field.trim().toLowerCase());
    if (kind !== "dialogue") continue;
    const fields = assFields(value, format.length);
    if (!fields) continue;
    const startMs = assMs(fields[format.indexOf("start")]);
    const endMs = assMs(fields[format.indexOf("end")]);
    const body = fields[format.indexOf("text")] ?? "";
    // `\p1` switches to vector drawing mode: its "text" is path commands, not dialogue.
    if (startMs === undefined || endMs === undefined || /\{[^}]*\\p[1-9]/.test(body)) continue;
    const cueText = assText(body);
    if (cueText) cues.push({ startMs, endMs, text: cueText });
  }
  return cues;
}

/**
 * Pure subtitle planning and conversion. External text files become WebVTT for a native `<track>`;
 * everything else is routed to the cheapest PMS path that still shows it.
 */
export const Subtitles = {
  plan: (stream: Stream | undefined): SubtitlePlan => {
    if (!stream) return { kind: "Off" };
    const codec = stream.codec?.toLowerCase();
    const format = codec === undefined ? undefined : clientFormats[codec];
    if (stream.key !== undefined && format !== undefined)
      return { kind: "Client", stream, key: stream.key, format };
    // Real PMS over `protocol=hls` returns ASS segments outside the HLS playlist
    // (`location: "segments-subs"`) and 404s on every HLS subtitle path, so no WebVTT rendition
    // ever reaches the browser. Embedded subtitles (and non-client external formats) therefore
    // burn; external SRT/ASS/VTT files still take the zero-transcode `Client` path above.
    return { kind: "Burn", stream };
  },

  /**
   * The transcoder request a subtitle plan needs. Off and client-rendered subtitles leave the
   * video untouched unless an explicit audio choice (`audioChosen`) already requires the transcoder.
   */
  delivery: (plan: SubtitlePlan, audioChosen: boolean): TrackDelivery => {
    switch (plan.kind) {
      case "Burn":
        return { kind: "Transcoded", subtitles: "burn" };
      case "Off":
      case "Client":
        return audioChosen ? { kind: "Transcoded", subtitles: "off" } : { kind: "ServerDefault" };
    }
  },

  /**
   * What it costs to have the server encode `video` for a subtitle, without HDR and with sound in
   * two channels, unless that is AAC, which it passes on. Undefined when that is nothing one would
   * miss.
   */
  loss: (video: Stream | undefined, audio: Stream | undefined): string | undefined => {
    const lost = [
      ...(Streams.isHdr(video) ? ["HDR"] : []),
      ...((audio?.channels ?? 0) > 2 && audio?.codec !== "aac" ? ["surround sound"] : []),
    ];
    return lost.length === 0
      ? undefined
      : `Your server draws these into the picture, so you lose ${lost.join(" and ")}.`;
  },

  /** WebVTT for the browser, or why the file could not be read. */
  toWebVtt: (text: string, format: ClientFormat): Result.Result<string, string> => {
    if (format === "vtt") {
      const vtt = normalize(text);
      return /^WEBVTT(?:[ \t\n]|$)/.test(vtt)
        ? Result.succeed(vtt)
        : Result.fail("the file does not start with a WEBVTT header");
    }
    const cues = format === "srt" ? srtCues(text) : assCues(text);
    return cues.length > 0
      ? Result.succeed(render(cues))
      : Result.fail(`no ${format.toUpperCase()} cues with valid timings were found`);
  },

  /** Whether a WebVTT file says how its lines look. */
  isStyled: (vtt: string) => /^STYLE[ \t]*$/m.test(vtt),

  /** Fetch an external subtitle file from the verified server and convert it to WebVTT. */
  load: (
    ctx: PlexContext,
    server: VerifiedServer,
    plan: Extract<SubtitlePlan, { readonly kind: "Client" }>,
  ) => {
    const op = `Load subtitle stream ${plan.stream.id}`;
    return Effect.fromResult(ServerPath.resolve(server.uri, plan.key)).pipe(
      Effect.mapError(
        (why) =>
          new UnsafeServerPath({
            key: plan.key,
            message:
              "The Plex server named an address for these subtitles that Multiplex does not trust, so they were not loaded. Pick another subtitle.",
            detail: `${op}: ${why}, so the server token was not sent.`,
          }),
      ),
      Effect.flatMap((url) =>
        requestText(op, url, {
          identity: ctx.identity,
          token: server.accessToken,
          accept: "text/plain, text/vtt, */*",
        }),
      ),
      Effect.flatMap((text) =>
        Effect.fromResult(Subtitles.toWebVtt(text, plan.format)).pipe(
          Effect.mapError(
            (why) =>
              new SubtitleUnavailable({
                streamId: plan.stream.id,
                message:
                  "These subtitles could not be shown because their file is damaged or empty. Playback continues without them. Pick another subtitle.",
                detail: `${op}: ${why}`,
              }),
          ),
        ),
      ),
    );
  },
} as const;
