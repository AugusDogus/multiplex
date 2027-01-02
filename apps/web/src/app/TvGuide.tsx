import { Result } from "effect";
import { type ReactNode, useEffect, useMemo, useRef, useState } from "react";
import { Skelly } from "use-skelly/react";
import type { VerifiedServer } from "../client/discovery";
import { type ChannelGuide, Guide, type GuideWindow, type Program } from "../client/guide";
import type { WebClient } from "../client/index";
import type { Channel } from "../client/library";
import { Tooltip, TooltipPopup, TooltipTrigger } from "../components/ui/tooltip";
import { cn } from "../lib/utils";
import { useStored } from "./kept";
import { useNearViewport } from "./nearViewport";
import { theGuide } from "./pageCache";
import { runResult } from "./run";
import { usePageCache } from "./warm";
import { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { LoadFailed, ProblemText } from "../components/ui/problem";
import { Picture, useServerPicture } from "./serverImages";

/** As tall in the column of channels as in the programs beside it. */
const rowHeight = "h-22 lg:h-16";

/** As many channels as a tall window shows. */
const firstRows = 20;

const minuteMs = 60_000;
const guideAgeMs = 5 * minuteMs;
/** The part of the hours on screen from which a program is a long one. */
const longFraction = 0.5;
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

/** How the reading goes. What was read before stays on screen whatever comes of it. */
type Reading =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly problem: Problem }
  | { readonly kind: "Loaded" };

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
  const { guide: store } = usePageCache();
  const kept = useStored(store, theGuide);
  const [reading, setReading] = useState<Reading>({ kind: "Loading" });
  const guides = useMemo(
    () =>
      channels.map((channel): ChannelGuide => ({
        channel,
        programs: kept?.find((airs) => airs.channel === channel.id)?.programs ?? [],
      })),
    [channels, kept],
  );
  // One from yesterday says nothing of what is on.
  const isKnown =
    reading.kind === "Loaded" ||
    guides.some(({ programs }) => Guide.airing(programs, now) !== undefined);
  const [attempt, setAttempt] = useState(0);
  const latest = useRef(guides);
  latest.current = guides;
  const asked = useRef({ server, channels });
  asked.current = { server, channels };
  const channelIds = channels.map(({ id }) => id).join();
  /** Plex corrects its listings as it goes, so an open guide reads them again now and then. */
  const reread = Math.floor((now - startMs) / guideAgeMs);

  useEffect(() => {
    let cancelled = false;
    const { server: on, channels: of } = asked.current;
    void runResult(client.guide(on, of, Guide.window(startMs))).then((result) => {
      if (cancelled) return;
      if (Result.isFailure(result))
        return setReading({ kind: "Failed", problem: Problem.of(result.failure) });
      const known = latest.current;
      const fresh = Guide.refreshed(known, result.success, Guide.window(startMs), Date.now());
      store.set(
        theGuide,
        fresh.map(({ channel, programs }) => ({ channel: channel.id, programs })),
      );
      setReading({ kind: "Loaded" });
    });
    return () => {
      cancelled = true;
    };
    // The same server and channels come again as the app opens, and are no reason to ask again.
  }, [client, server.uri, channelIds, startMs, attempt, reread, store]);

  return (
    <div className="flex flex-col gap-3">
      {reading.kind === "Failed" && !isKnown ? (
        <LoadFailed
          what="the TV guide"
          problem={{
            ...reading.problem,
            text: `${reading.problem.text} You can still watch every channel.`,
          }}
          onRetry={() => setAttempt((a) => a + 1)}
        />
      ) : null}
      {reading.kind === "Loaded" && Guide.isEmpty(guides) ? (
        <EmptyGuide
          client={client}
          server={server}
          channels={channels}
          onAsked={() => setAttempt((a) => a + 1)}
        />
      ) : null}
      <GuideGrid
        window={Guide.window(startMs)}
        now={now}
        loading={reading.kind === "Loading" && !isKnown}
        guides={guides}
        onTune={props.onTune}
      />
    </div>
  );
}

type Refresh =
  | { readonly kind: "Idle" }
  | { readonly kind: "Asking" }
  | { readonly kind: "Asked" }
  | { readonly kind: "Failed"; readonly problem: Problem };

/** Why every row of the guide is empty, and the way to have the server fetch it again. */
function EmptyGuide(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly channels: readonly Channel[];
  readonly onAsked: () => void;
}) {
  const { client, server, channels } = props;
  const [refresh, setRefresh] = useState<Refresh>({ kind: "Idle" });

  async function ask() {
    setRefresh({ kind: "Asking" });
    const result = await runResult(client.reloadGuide(server, channels));
    if (Result.isFailure(result))
      return setRefresh({
        kind: "Failed",
        problem: Problem.of(result.failure, { before: "The guide was not refreshed." }),
      });
    setRefresh({ kind: "Asked" });
    props.onAsked();
  }

  return (
    <div className="bg-muted/30 flex flex-col gap-3 rounded-xl border p-4 text-sm sm:flex-row sm:items-center sm:justify-between">
      <div className="min-w-0">
        <p className="font-medium">Guide data unavailable</p>
        {refresh.kind === "Failed" ? (
          <ProblemText problem={refresh.problem} />
        ) : (
          <p className="text-muted-foreground text-pretty" role="status">
            {refresh.kind === "Asked"
              ? `${server.name} is fetching its guide, which can take a few minutes. It shows up here by itself.`
              : `${server.name} has no programs for these channels. You can still watch every one of them.`}
          </p>
        )}
      </div>
      {Guide.recorders(channels).length === 0 ? null : (
        <Button
          type="button"
          variant="outline"
          className="shrink-0"
          loading={refresh.kind === "Asking"}
          onClick={() => void ask()}
        >
          Refresh Guide
        </Button>
      )}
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
        <div className="bg-muted/20 flex w-24 shrink-0 flex-col border-r lg:w-56">
          {/* Here rather than on the line below, where it would cover the hours. */}
          <time className="flex h-8 items-center justify-center text-[11px] font-semibold whitespace-nowrap tabular-nums lg:text-sm">
            Now {clock(now)}
          </time>
          {guides.map(({ channel }) => (
            <ChannelButton
              key={channel.id}
              channel={channel}
              onClick={() => props.onTune(channel)}
            />
          ))}
        </div>
        {/* A narrow window shows fewer of the hours, and scrolls to the others. */}
        <div className="min-w-0 flex-1 overflow-x-auto overscroll-x-contain">
          <div className="relative min-w-[45rem]">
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
            {guides.map((guide, index) => (
              <Row
                key={guide.channel.id}
                isFirst={index < firstRows}
                guide={guide}
                now={now}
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
      </div>
    </section>
  );
}

/**
 * Every channel has a box of the same size for its logo, which is square with one and very wide with
 * another. A faint edge keeps a dark one apart from a dark page, and a white one from a light page.
 */
function ChannelButton(props: { readonly channel: Channel; readonly onClick: () => void }) {
  const { channel } = props;
  const logo = useServerPicture(channel.thumb, 160, 160);
  return (
    <Tooltip>
      <TooltipTrigger
        render={
          <button
            type="button"
            aria-label={`Watch ${channel.title}`}
            onClick={props.onClick}
            className={cn(
              "hover:bg-muted/50 focus-visible:ring-ring flex w-full cursor-pointer flex-col items-center justify-center gap-1 border-t p-1.5 text-center transition-colors outline-none focus-visible:ring-2 focus-visible:ring-inset lg:flex-row lg:justify-start lg:gap-3 lg:p-2 lg:text-left",
              rowHeight,
            )}
          />
        }
      >
        <span className="flex h-10 w-20 shrink-0 items-center justify-center lg:h-11">
          <Picture
            of={logo}
            alt=""
            className="object-contain drop-shadow-[0_0_1px_var(--foreground)]"
            icon={
              <span
                aria-hidden="true"
                className="bg-muted text-muted-foreground flex size-full items-center justify-center rounded px-1 text-sm font-bold"
              >
                <span className="truncate">{channel.callSign ?? channel.title.slice(0, 1)}</span>
              </span>
            }
          />
        </span>
        <span className="grid max-w-full min-w-0">
          <span className="truncate text-[11px] leading-tight font-medium lg:text-sm lg:leading-normal">
            {channel.title}
          </span>
          {channel.vcn === undefined ? null : (
            <span className="text-muted-foreground truncate text-[11px] leading-tight tabular-nums lg:text-xs lg:leading-normal">
              {channel.vcn}
            </span>
          )}
        </span>
      </TooltipTrigger>
      {/* The name is often cut off here. */}
      <TooltipPopup side="right" className="max-w-xs">
        <span className="grid gap-0.5">
          <span className="font-semibold">{channel.title}</span>
          {channel.vcn === undefined ? null : (
            <span className="text-muted-foreground">Channel {channel.vcn}</span>
          )}
        </span>
      </TooltipPopup>
    </Tooltip>
  );
}

function Row(props: {
  readonly guide: ChannelGuide;
  /** Near the top, where the page opens, it is there from the first frame. */
  readonly isFirst: boolean;
  readonly now: number;
  readonly window: GuideWindow;
  readonly loading: boolean;
  readonly onTune: (channel: Channel) => void;
}) {
  const { guide, now, window } = props;
  // A recorder can have hundreds of channels, each with a day of programs.
  const [row, near] = useNearViewport<HTMLDivElement>();
  if (!near && !props.isFirst) return <div ref={row} className={cn("border-t", rowHeight)} />;
  if (props.loading)
    return (
      <Skelly name="tv-guide-row" loading visual="shimmer">
        <div className={cn("flex gap-1 border-t p-0.5", rowHeight)} aria-busy="true">
          <span className="sr-only">Loading the guide for {guide.channel.title}</span>
          <div className="bg-muted h-full w-1/4 rounded-md" />
          <div className="bg-muted h-full w-1/3 rounded-md" />
          <div className="bg-muted h-full flex-1 rounded-md" />
        </div>
      </Skelly>
    );
  if (guide.programs.length === 0)
    return (
      <div className={cn("border-t p-0.5", rowHeight)}>
        <div className="bg-muted/50 text-muted-foreground flex h-full items-center justify-center rounded-md text-sm">
          No programming scheduled
        </div>
      </div>
    );
  return (
    <div className={cn("relative border-t", rowHeight)}>
      {guide.programs.map((program) => {
        const place = Guide.place(window, program);
        // Too narrow to see or press.
        if (place === undefined || place.width < 0.003) return null;
        return (
          <ProgramCell
            key={program.beginsAtMs}
            program={program}
            isOn={program.beginsAtMs <= now && now < program.endsAtMs}
            left={percent(place.start)}
            width={percent(place.width)}
            isLong={place.width >= longFraction}
            onClick={() => props.onTune(guide.channel)}
          />
        );
      })}
    </div>
  );
}

function ProgramCell(props: {
  readonly program: Program;
  /** Whether it is on now. */
  readonly isOn: boolean;
  readonly left: string;
  readonly width: string;
  readonly isLong: boolean;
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
    // The middle of a long program can be far from the pointer, or out of view.
    <Tooltip trackCursorAxis={props.isLong ? "x" : "none"}>
      <TooltipTrigger
        render={
          <button
            type="button"
            aria-label={`${program.title}, ${times}`}
            onClick={props.onClick}
            style={{ left: props.left, width: props.width }}
            className={cn(
              "border-card focus-visible:ring-ring absolute inset-y-0 flex cursor-pointer flex-col items-start overflow-clip rounded-md border-2 p-2 text-left transition-colors outline-none focus-visible:ring-2",
              props.isOn
                ? "bg-[color-mix(in_srgb,var(--card),var(--foreground)_22%)] hover:bg-[color-mix(in_srgb,var(--card),var(--foreground)_28%)]"
                : "bg-[color-mix(in_srgb,var(--card),var(--foreground)_6%)] hover:bg-[color-mix(in_srgb,var(--card),var(--foreground)_12%)]",
            )}
          />
        }
      >
        {/* Over the line that marks now, which would strike the title through, and in view for as
            long as any of the program is. */}
        <span className="sticky left-2 z-20 max-w-full truncate bg-inherit text-sm leading-tight font-semibold">
          {program.title}
        </span>
        {program.code === undefined ? null : (
          <span className="sticky left-2 z-20 max-w-full truncate bg-inherit text-xs leading-tight">
            {program.code}
          </span>
        )}
      </TooltipTrigger>
      {/* Below, since the hours are above the first channel. */}
      <TooltipPopup side="bottom" className="max-w-sm">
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
