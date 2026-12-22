import { Check, Link2, LogOut, Play, UserPlus } from "lucide-react";
import { useEffect, useState } from "react";
import { cn } from "~/lib/utils";
import { Avatar, AvatarFallback } from "./avatar";
import { Badge } from "./badge";
import { Button } from "./button";
import { MultiplexLimits } from "./tokens";

export type SeatView = {
  readonly name: string;
  readonly host: boolean;
  readonly you: boolean;
  /**
   * SyncPlay `Set.ready`: whether this seat's player has buffered enough to play smoothly.
   * Players report it on their own; `null` until the first report.
   */
  readonly ready: boolean | null;
};

export function SeatDots(props: { readonly seats: readonly SeatView[] }) {
  const shown = props.seats.slice(0, MultiplexLimits.seatsMax);
  return (
    <span
      className="mpx-seat-dots inline-flex items-center gap-1.5"
      role="img"
      aria-label={`${props.seats.length} in room`}
    >
      {shown.map((seat) => (
        <span
          key={seat.name}
          className={cn(
            "mpx-seat-dot size-2.5 rounded-full ring-1 ring-white/20",
            seat.ready === true ? "bg-emerald-400" : "bg-amber-400",
          )}
          data-host={seat.host}
          data-ready={seat.ready === true}
        />
      ))}
    </span>
  );
}

const initial = (name: string) => name.trim().slice(0, 1).toUpperCase() || "?";

function SeatRow(props: { readonly seats: readonly SeatView[] }) {
  const shown = props.seats.slice(0, MultiplexLimits.seatsMax);
  return (
    <div className="bg-card/80 rounded-2xl border p-6">
      <div className="mb-4 flex items-center justify-between gap-4">
        <h2 className="text-lg font-semibold">Participants</h2>
        <span className="text-muted-foreground text-sm">
          {shown.length} {shown.length === 1 ? "viewer" : "viewers"}
        </span>
      </div>
      <ul className="grid gap-3 sm:grid-cols-2" aria-label="Seats">
        {shown.map((seat) => (
          <li
            key={seat.name}
            className="mpx-seat bg-background/70 flex items-center gap-3 rounded-xl border p-3"
            data-host={seat.host}
            data-ready={seat.ready === true}
          >
            <div className="relative shrink-0">
              <Avatar className="size-10">
                <AvatarFallback className="text-sm font-medium">
                  {initial(seat.name)}
                </AvatarFallback>
              </Avatar>
              <span
                className={cn(
                  "ring-background absolute -right-0.5 -bottom-0.5 size-3 rounded-full ring-2",
                  seat.ready === true ? "bg-emerald-500" : "bg-amber-400",
                )}
                aria-hidden="true"
              />
            </div>
            <div className="min-w-0 flex-1">
              <p className="mpx-seat__name truncate text-sm font-medium">
                {seat.name}
                {seat.you ? " (you)" : ""}
              </p>
              <p className="mpx-seat__state text-muted-foreground text-xs">
                {seat.host ? "Host · " : ""}
                {seat.ready === true ? "Ready" : "Buffering"}
              </p>
            </div>
          </li>
        ))}
      </ul>
    </div>
  );
}

export type CopyOutcome = "Copied" | "Failed";

type RoomLink = {
  readonly url: string;
  readonly copy: () => Promise<CopyOutcome>;
};

const copiedMs = 2000;

type CopyState =
  | { readonly kind: "Idle" }
  | { readonly kind: "Copied"; readonly at: number }
  | { readonly kind: "Failed"; readonly at: number };

/** Renders into a wrapping flex row: the button in place, its outcome on a full line below. */
function CopyLinkButton(props: { readonly link: RoomLink }) {
  const [state, setState] = useState<CopyState>({ kind: "Idle" });
  useEffect(() => {
    if (state.kind === "Idle") return;
    const timer = setTimeout(
      () => setState({ kind: "Idle" }),
      state.kind === "Copied" ? copiedMs : copiedMs * 3,
    );
    return () => clearTimeout(timer);
  }, [state]);
  const copied = state.kind === "Copied";
  return (
    <>
      <button
        type="button"
        className="mpx-button mpx-copy border-input bg-popover text-foreground hover:bg-accent/60 inline-flex h-10 cursor-pointer items-center gap-2 rounded-lg border px-3.5 text-base font-medium transition-colors sm:h-9 sm:text-sm"
        data-state={state.kind}
        onClick={async () => {
          const outcome = await props.link.copy();
          setState({ kind: outcome, at: Date.now() });
        }}
      >
        {copied ? <Check className="size-4" /> : <Link2 className="size-4" />}
        <span className="mpx-copy__labels grid">
          <span
            className={cn("col-start-1 row-start-1", copied && "invisible")}
            aria-hidden={copied}
          >
            Copy room link
          </span>
          <span
            className={cn("col-start-1 row-start-1", !copied && "invisible")}
            aria-hidden={!copied}
          >
            Copied
          </span>
        </span>
      </button>
      {state.kind === "Idle" ? null : (
        <p
          key={state.at}
          className="mpx-toast text-muted-foreground order-last basis-full text-xs wrap-anywhere"
          role="status"
          data-tone={state.kind}
        >
          {state.kind === "Copied" ? (
            "Room link copied. Only friends invited on Plex can open it."
          ) : (
            <>
              The browser blocked copying. Room link for invited friends:{" "}
              <code>{props.link.url}</code>
            </>
          )}
        </p>
      )}
    </>
  );
}

/** Who Start is waiting on, or `null` once every seat has buffered. */
function bufferingStatus(seats: readonly SeatView[]): string | null {
  const waiting = seats.filter((seat) => seat.ready !== true);
  if (seats.length > 0 && waiting.length === 0) return null;
  if (waiting.length !== 1 && waiting.length === seats.length)
    return "Waiting for everyone to buffer";
  if (waiting.length > 2) return `Waiting for ${waiting.length} viewers to buffer`;
  const names = waiting.map((seat) => (seat.you ? "you" : seat.name));
  return `Waiting for ${names.join(" and ")} to buffer`;
}

export type RoomPhase = "lobby" | "live";

export type RoomProps = {
  readonly title: string;
  readonly seats: readonly SeatView[];
  readonly isHost: boolean;
  readonly onStart: () => void;
  readonly onLeave: () => void;
  readonly link?: RoomLink;
  readonly onInviteFriends?: () => void;
};

/**
 * v1 Watch Together Lobby card: frosted LobbyHero + LobbyParticipants with automatic buffer
 * readiness (no manual Ready button).
 */
export function Room(props: RoomProps) {
  const buffering = bufferingStatus(props.seats);
  return (
    <section
      className="mpx-room mx-auto flex w-full max-w-4xl flex-col gap-6 p-4 md:p-8"
      data-phase="lobby"
    >
      <div className="frost shadow-glass flex flex-col gap-5 rounded-2xl border bg-(--glass-card) p-6">
        <div className="flex flex-col gap-2">
          <Badge variant="secondary" className="w-fit px-2">
            Watch Together Lobby
          </Badge>
          <h1 className="text-2xl font-bold tracking-tight md:text-3xl">{props.title}</h1>
        </div>

        <div className="flex flex-wrap items-center gap-2.5">
          {props.isHost ? (
            <Button
              type="button"
              variant={buffering === null ? "default" : "secondary"}
              size="lg"
              disabled={buffering !== null}
              onClick={props.onStart}
            >
              <Play className="fill-current" />
              Start
            </Button>
          ) : (
            <span className="text-muted-foreground text-sm">Waiting for the host to start</span>
          )}
          {props.isHost && props.onInviteFriends ? (
            <Button type="button" variant="secondary" size="lg" onClick={props.onInviteFriends}>
              <UserPlus />
              Invite friends
            </Button>
          ) : null}
          {props.link ? <CopyLinkButton link={props.link} /> : null}
          <Button
            type="button"
            variant="ghost"
            size="lg"
            className="ml-auto"
            onClick={props.onLeave}
          >
            <LogOut />
            Leave
          </Button>
          {props.isHost && buffering !== null ? (
            <p className="text-muted-foreground order-last basis-full text-sm" role="status">
              {buffering}
            </p>
          ) : null}
        </div>
      </div>

      <SeatRow seats={props.seats} />
    </section>
  );
}
