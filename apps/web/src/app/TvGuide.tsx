import { Result } from "effect";
import { type ReactNode, useEffect, useState } from "react";
import { Skelly } from "use-skelly/react";
import type { VerifiedServer } from "../client/discovery";
import { type ChannelGuide, Guide, type GuideWindow, type Program } from "../client/guide";
import type { WebClient } from "../client/index";
import type { Channel } from "../client/library";
import { Button } from "../components/ui/button";
import { Tooltip, TooltipPopup, TooltipTrigger } from "../components/ui/tooltip";
import { cn } from "../lib/utils";
import { describe, runResult } from "./run";
import { useServerImage } from "./serverImages";

const programTones = [
  "bg-blue-500/70 hover:bg-blue-400/80",
  "bg-green-500/70 hover:bg-green-400/80",
  "bg-purple-500/70 hover:bg-purple-400/80",
  "bg-orange-500/70 hover:bg-orange-400/80",
  "bg-pink-500/70 hover:bg-pink-400/80",
  "bg-teal-500/70 hover:bg-teal-400/80",
  "bg-red-500/70 hover:bg-red-400/80",
  "bg-indigo-500/70 hover:bg-indigo-400/80",
  "bg-yellow-500/70 hover:bg-yellow-400/80",
  "bg-cyan-500/70 hover:bg-cyan-400/80",
] as const;

const minuteMs = 60_000;
const guideAgeMs = 5 * minuteMs;
const clock = (ms: number) =>
  new Date(ms).toLocaleTimeString(undefined, { hour: "numeric", minute: "2-digit" });
const percent = (fraction: number) => `${fraction * 100}%`;

/** The time, kept to the minute. */
function useNow() {
  const [now, setNow] = useState(Date.now);
  useEffect(() => {
    const timer = window.setInterval(() => setNow(Date.now()), minuteMs);
    return () => window.clearInterval(timer);
  }, []);
  return now;
}

type Listings =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
  | { readonly kind: "Loaded"; readonly guides: readonly ChannelGuide[] };

/** What every channel airs over the next four hours. Choosing a channel or program tunes it. */
export function TvGuide(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly channels: readonly Channel[];
  readonly onTune: (channel: Channel) => void;
}) {
  const { client, server, channels } = props;
  const now = useNow();
  const { startMs } = Guide.window(now);
  const [listings, setListings] = useState<Listings>({ kind: "Loading" });
  const [attempt, setAttempt] = useState(0);
  /** Plex corrects its listings as it goes, so an open guide reads them again now and then. */
  const reread = Math.floor((now - startMs) / guideAgeMs);

  useEffect(() => {
    let cancelled = false;
    void runResult(client.guide(server, channels, Guide.window(startMs))).then((result) => {
      if (cancelled) return;
      setListings((current) => {
        const known = current.kind === "Loaded" ? current.guides : [];
        if (Result.isSuccess(result))
          return {
            kind: "Loaded",
            guides: Guide.refreshed(known, result.success, Guide.window(startMs), Date.now()),
          };
        // What is on screen is still right; the next read may work.
        return known.length > 0 ? current : { kind: "Failed", message: describe(result.failure) };
      });
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, channels, startMs, attempt, reread]);

  return (
    <div className="flex flex-col gap-3">
      {listings.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          Could not load the TV guide: {listings.message} Channels can still be tuned.{" "}
          <Button type="button" variant="ghost" size="sm" onClick={() => setAttempt((a) => a + 1)}>
            Retry
          </Button>
        </p>
      ) : null}
      <GuideGrid
        window={Guide.window(startMs)}
        now={now}
        loading={listings.kind === "Loading"}
        guides={
          listings.kind === "Loaded"
            ? listings.guides
            : channels.map((channel) => ({ channel, programs: [] }))
        }
        onTune={props.onTune}
      />
    </div>
  );
}

function GuideGrid(props: {
  readonly window: GuideWindow;
  readonly now: number;
  readonly loading: boolean;
  readonly guides: readonly ChannelGuide[];
  readonly onTune: (channel: Channel) => void;
}) {
  const { window, now, guides } = props;
  const elapsed = (now - window.startMs) / (window.endMs - window.startMs);
  return (
    <section
      aria-label="TV guide"
      className="bg-card text-card-foreground relative w-full overflow-hidden rounded-xl border shadow-sm"
    >
      <div className="flex">
        <div className="bg-muted/20 flex w-20 shrink-0 flex-col border-r lg:w-48">
          {/* Here rather than on the line below, where it would cover the hours. */}
          <time
            className="flex h-8 items-center justify-center text-xs font-semibold tabular-nums lg:text-sm"
            aria-label={`Now ${clock(now)}`}
          >
            {clock(now)}
          </time>
          {guides.map(({ channel }) => (
            <ChannelButton
              key={channel.id}
              channel={channel}
              onClick={() => props.onTune(channel)}
            />
          ))}
        </div>
        <div className="relative min-w-0 flex-1">
          <div className="flex h-8">
            {Guide.slots(window).map((slot) => (
              <div
                key={slot}
                className="text-muted-foreground flex min-w-0 flex-1 items-center border-l pl-2 text-xs font-medium whitespace-nowrap first:border-l-0 lg:text-sm"
              >
                {clock(slot)}
              </div>
            ))}
          </div>
          {guides.map((guide, row) => (
            <Row
              key={guide.channel.id}
              guide={guide}
              row={row}
              window={window}
              loading={props.loading}
              onTune={props.onTune}
            />
          ))}
          {elapsed >= 0 && elapsed <= 1 ? (
            <div
              aria-hidden="true"
              className="bg-primary pointer-events-none absolute top-8 bottom-0 z-10 w-0.5 -translate-x-1/2"
              style={{ left: percent(elapsed) }}
            >
              <div className="bg-primary absolute -top-1 left-1/2 size-2 -translate-x-1/2 rounded-full" />
            </div>
          ) : null}
        </div>
      </div>
    </section>
  );
}

function ChannelButton(props: { readonly channel: Channel; readonly onClick: () => void }) {
  const { channel } = props;
  const logo = useServerImage(channel.thumb, 80, 80);
  return (
    <button
      type="button"
      aria-label={`Watch ${channel.title}`}
      onClick={props.onClick}
      className="hover:bg-muted/50 focus-visible:ring-ring flex h-16 w-full cursor-pointer items-center gap-3 border-t p-2 text-left transition-colors outline-none focus-visible:ring-2 focus-visible:ring-inset"
    >
      {logo === undefined ? (
        <span
          aria-hidden="true"
          className="bg-muted text-muted-foreground flex size-10 shrink-0 items-center justify-center rounded text-sm font-bold"
        >
          {channel.vcn ?? channel.title.slice(0, 1)}
        </span>
      ) : (
        <img src={logo} alt="" className="size-10 shrink-0 rounded object-contain" />
      )}
      <span className="hidden min-w-0 lg:grid">
        <span className="truncate text-sm font-medium">{channel.title}</span>
        {channel.vcn === undefined ? null : (
          <span className="text-muted-foreground truncate text-xs">Channel {channel.vcn}</span>
        )}
      </span>
    </button>
  );
}

function Row(props: {
  readonly guide: ChannelGuide;
  readonly row: number;
  readonly window: GuideWindow;
  readonly loading: boolean;
  readonly onTune: (channel: Channel) => void;
}) {
  const { guide, row, window } = props;
  if (props.loading)
    return (
      <Skelly name="tv-guide-row" loading visual="shimmer">
        <div className="flex h-16 gap-1 border-t p-0.5" aria-busy="true">
          <span className="sr-only">Loading the guide for {guide.channel.title}</span>
          <div className="bg-muted h-full w-1/4 rounded-md" />
          <div className="bg-muted h-full w-1/3 rounded-md" />
          <div className="bg-muted h-full flex-1 rounded-md" />
        </div>
      </Skelly>
    );
  if (guide.programs.length === 0)
    return (
      <div className="h-16 border-t p-0.5">
        <div className="bg-muted/50 text-muted-foreground flex h-full items-center justify-center rounded-md text-sm">
          No programming scheduled
        </div>
      </div>
    );
  return (
    <div className="relative h-16 border-t">
      {guide.programs.map((program, index) => {
        const place = Guide.place(window, program);
        // Too narrow to see or press.
        if (place === undefined || place.width < 0.003) return null;
        return (
          <ProgramCell
            key={program.beginsAtMs}
            program={program}
            tone={programTones[(row + index) % programTones.length] ?? programTones[0]}
            left={percent(place.start)}
            width={percent(place.width)}
            onClick={() => props.onTune(guide.channel)}
          />
        );
      })}
    </div>
  );
}

function ProgramCell(props: {
  readonly program: Program;
  readonly tone: string;
  readonly left: string;
  readonly width: string;
  readonly onClick: () => void;
}) {
  const { program } = props;
  const times = `${clock(program.beginsAtMs)} to ${clock(program.endsAtMs)}`;
  const lines: readonly ReactNode[] = [
    program.episode,
    program.code,
    times,
    program.summary,
  ].filter((line) => line !== undefined && line !== "");
  return (
    <Tooltip>
      <TooltipTrigger
        render={
          <button
            type="button"
            aria-label={`${program.title}, ${times}`}
            onClick={props.onClick}
            style={{ left: props.left, width: props.width }}
            className={cn(
              "border-card focus-visible:ring-ring absolute inset-y-0 flex cursor-pointer flex-col items-start overflow-hidden rounded-md border-2 p-2 text-left text-white transition-colors outline-none focus-visible:ring-2",
              props.tone,
            )}
          />
        }
      >
        {/* Over the line that marks now, which would strike the title through. */}
        <span className="relative z-20 w-full truncate text-sm leading-tight font-semibold drop-shadow-sm">
          {program.title}
        </span>
        {program.code === undefined ? null : (
          <span className="relative z-20 w-full truncate text-xs leading-tight text-white/90 drop-shadow-sm">
            {program.code}
          </span>
        )}
      </TooltipTrigger>
      <TooltipPopup className="max-w-sm">
        <span className="grid gap-0.5">
          <span className="font-semibold">{program.title}</span>
          {lines.map((line, index) => (
            <span key={index} className="text-muted-foreground line-clamp-3">
              {line}
            </span>
          ))}
        </span>
      </TooltipPopup>
    </Tooltip>
  );
}
