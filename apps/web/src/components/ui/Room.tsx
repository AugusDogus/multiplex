import { Check, Link2, LogOut, Play, UserPlus, Users } from "lucide-react";
import { type ReactNode, useEffect, useState } from "react";
import { cn } from "~/lib/utils";
import { Avatar, AvatarFallback, AvatarImage } from "./avatar";
import { Badge } from "./badge";
import { Button } from "./button";
import { MultiplexLimits } from "./tokens";

export type SeatView = {
  readonly name: string;
  readonly picture?: string | undefined;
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
      {shown.map((seat, index) => (
        <span
          key={`${seat.name}-${index}`}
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

/** Someone the room was made for, whether or not they are here yet. */
export type PersonView = {
  readonly name: string;
  readonly picture?: string | undefined;
  readonly you: boolean;
  readonly status: "In lobby" | "Invited";
  /** Their place in the room, once they are connected, with all their devices taken together. */
  readonly seat?: SeatView | undefined;
};

/**
 * SyncPlay seats use account names, rooms display names: "Viewer 36" is seated as "viewer36", and
 * as "viewer36_" on a second device.
 */
const seatKey = (name: string) => name.toLowerCase().replace(/\s+|_+$/g, "");

/** One place for the devices one person is here with: ready once every one of them is. */
const joined = (devices: readonly SeatView[]): SeatView | undefined => {
  const seat = devices.find((device) => device.you) ?? devices[0];
  if (!seat) return undefined;
  const waiting = devices.find((device) => device.ready !== true);
  return {
    ...seat,
    host: devices.some((device) => device.host),
    ready: waiting ? waiting.ready : true,
  };
};

export const People = {
  /**
   * Everyone invited, in the room's order, then anyone connected the invite list does not name.
   * Seats carry names only, so a person is here when a seat has theirs.
   */
  of: (
    invited: readonly Pick<PersonView, "name" | "you" | "picture">[],
    seats: readonly SeatView[],
  ): readonly PersonView[] => {
    const sits = (person: { readonly name: string; readonly you: boolean }, seat: SeatView) =>
      (person.you && seat.you) || seatKey(person.name) === seatKey(seat.name);
    const seated = invited.map((person): PersonView => {
      const seat = joined(seats.filter((s) => sits(person, s)));
      return { ...person, seat, status: person.you || seat ? "In lobby" : "Invited" };
    });
    const others = seats.filter(
      (seat) => !seat.you && !seated.some((person) => sits(person, seat)),
    );
    return [
      ...seated,
      ...others
        .filter((seat, i) => others.findIndex((s) => seatKey(s.name) === seatKey(seat.name)) === i)
        .map((seat): PersonView => {
          const devices = others.filter((s) => seatKey(s.name) === seatKey(seat.name));
          return { name: seat.name, you: false, status: "In lobby", seat: joined(devices) };
        }),
    ];
  },
  /** Whether two names are one person's, whichever of the two ways above they are written. */
  isSame: (a: string, b: string): boolean => seatKey(a) === seatKey(b),
  /** Who is in the room now, each person once and by the name the lobby gives them. */
  here: (people: readonly PersonView[]): readonly SeatView[] =>
    people.flatMap(({ name, picture, seat }) => (seat ? [{ ...seat, name, picture }] : [])),
} as const;

function Participants(props: { readonly people: readonly PersonView[] }) {
  return (
    <div className="rounded-2xl border p-6">
      <div className="mb-4 flex items-center justify-between gap-4">
        <h2 className="text-xl font-semibold">Participants</h2>
        <span className="text-muted-foreground text-sm">{props.people.length} invited</span>
      </div>
      <ul className="grid gap-3 sm:grid-cols-2 lg:grid-cols-3" aria-label="Participants">
        {props.people.map((person, index) => (
          <li
            key={`${person.name}-${index}`}
            className="mpx-seat bg-card flex items-center gap-3 rounded-xl border p-3"
            data-status={person.status}
            data-seat={person.seat?.name}
            data-ready={person.seat?.ready === true}
          >
            <div className="relative shrink-0">
              <Avatar className="size-11">
                {person.picture ? <AvatarImage src={person.picture} alt="" /> : null}
                <AvatarFallback className="text-xs font-medium">
                  {initial(person.name)}
                </AvatarFallback>
              </Avatar>
              <span
                className={cn(
                  "ring-card absolute -right-0.5 -bottom-0.5 size-3 rounded-full ring-2",
                  person.status === "In lobby" ? "bg-primary" : "bg-muted-foreground/40",
                )}
                aria-hidden="true"
              />
            </div>
            <div className="min-w-0">
              <p className="mpx-seat__name line-clamp-1 font-medium">
                {person.name}
                {person.you ? (
                  <span className="text-muted-foreground font-normal"> (You)</span>
                ) : null}
              </p>
              <p className="mpx-seat__state text-muted-foreground text-sm">
                {person.seat?.ready === true ? "Ready" : person.status}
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
        className="mpx-button mpx-copy border-input bg-popover text-foreground hover:bg-accent/60 inline-flex h-9 cursor-pointer items-center gap-2 rounded-lg border px-3 text-base font-medium transition-colors sm:h-8 sm:text-sm"
        data-state={state.kind}
        onClick={async () => {
          const outcome = await props.link.copy();
          setState({ kind: outcome, at: Date.now() });
        }}
      >
        {copied ? <Check className="size-4" /> : <Link2 className="size-4" />}
        <span className="mpx-copy__labels grid text-left">
          <span
            className={cn("col-start-1 row-start-1", copied && "invisible")}
            aria-hidden={copied}
          >
            Copy Room Link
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

/**
 * "Host" or "Guest", or nothing while the host is unknown (not seated, so any other seat could
 * only be guessed at).
 */
function seatRole(seat: SeatView, seats: readonly SeatView[]) {
  if (seat.host) return "Host";
  return seat.you || seats.some((s) => s.host) ? "Guest" : undefined;
}

export type RoomPanelProps = {
  readonly seats: readonly SeatView[];
  readonly link: RoomLink;
  readonly onLeave: () => void;
  /** The host's friend picker, shown in place of the roster until `done` runs. */
  readonly invite?: (done: () => void) => ReactNode;
};

/** A panel over the video, opened from the button beside the settings, and in their place. Always dark, as the video is. */
function OverVideo(props: { readonly label: string; readonly children: ReactNode }) {
  return (
    <div
      className="dark text-foreground animate-in fade-in-0 zoom-in-95 absolute right-4 bottom-[calc(100%-0.5rem)] z-20 max-h-[min(26rem,65cqh)] w-80 max-w-[calc(100%-2rem)] origin-[calc(100%-6rem)_100%] overflow-y-auto rounded-xl border border-white/15 bg-black/85 shadow-2xl backdrop-blur-xl duration-150 md:right-6"
      data-player-panel=""
      role="dialog"
      aria-label={props.label}
    >
      {props.children}
    </div>
  );
}

/** Picks who to watch with, before there is a room, while the video goes on. */
export const StartRoomPanel = (props: { readonly children: ReactNode }) => (
  <OverVideo label="Watch Together">
    <div className="flex flex-col gap-4 p-4">
      <h3 className="text-sm font-semibold">Watch Together</h3>
      {props.children}
    </div>
  </OverVideo>
);

/**
 * The room during playback, opened from the transport's Room button: who is here, Invite Friends
 * (host only), Copy Room Link and Leave Room.
 */
export function RoomPanel(props: RoomPanelProps) {
  const [inviting, setInviting] = useState(false);
  const shown = props.seats.slice(0, MultiplexLimits.seatsMax);
  return (
    <OverVideo label="Room">
      {inviting && props.invite ? (
        <div className="p-4">{props.invite(() => setInviting(false))}</div>
      ) : (
        <>
          <div className="flex items-center justify-between gap-4 px-4 pt-3.5 pb-1.5">
            <h3 className="text-sm font-semibold">Room</h3>
            <span className="text-muted-foreground text-xs">
              {props.seats.length} {props.seats.length === 1 ? "viewer" : "viewers"}
            </span>
          </div>
          <ul className="flex flex-col px-4 pb-2" aria-label="Participants">
            {shown.map((seat, index) => {
              const role = seatRole(seat, props.seats);
              return (
                <li key={`${seat.name}-${index}`} className="flex items-center gap-3 py-2">
                  <Avatar className="size-8">
                    {seat.picture ? <AvatarImage src={seat.picture} alt="" /> : null}
                    <AvatarFallback className="text-xs font-medium">
                      {initial(seat.name)}
                    </AvatarFallback>
                  </Avatar>
                  <div className="min-w-0 flex-1">
                    <p className="truncate text-sm font-medium">
                      {seat.name}
                      {seat.you ? " (you)" : ""}
                    </p>
                    {role ? <p className="text-muted-foreground text-xs">{role}</p> : null}
                  </div>
                  <span className="text-muted-foreground inline-flex shrink-0 items-center gap-1.5 text-xs">
                    <span
                      className={cn(
                        "size-2 rounded-full",
                        seat.ready === true ? "bg-emerald-400" : "bg-amber-400",
                      )}
                      aria-hidden="true"
                    />
                    {seat.ready === true ? "Ready" : "Buffering"}
                  </span>
                </li>
              );
            })}
          </ul>
          <div className="flex flex-wrap gap-2 border-t p-3 [&>button]:grow [&>button]:justify-center">
            {props.invite ? (
              <Button type="button" variant="secondary" size="lg" onClick={() => setInviting(true)}>
                <UserPlus />
                Invite Friends
              </Button>
            ) : null}
            <CopyLinkButton link={props.link} />
            <Button
              type="button"
              variant="ghost"
              size="lg"
              className="basis-full"
              onClick={props.onLeave}
            >
              <LogOut />
              Leave Room
            </Button>
          </div>
        </>
      )}
    </OverVideo>
  );
}

const named = (names: readonly string[]) => names.join(" and ");

/** Who has not come yet. Start waits for nobody. */
function lobbyStatus(people: readonly PersonView[], hasStarted: boolean): string {
  if (hasStarted) return "The room has started. Join when you like.";
  const others = people.filter((person) => !person.you);
  if (others.length === 0) return "Nobody else is invited yet. Invite friends, or start alone.";
  const missing = others.filter((person) => person.status === "Invited");
  if (missing.length === 0) return "Everyone is here. Start when you like.";
  const who =
    missing.length > 2
      ? `${missing.length} friends have`
      : `${named(missing.map((person) => person.name))} ${missing.length === 1 ? "has" : "have"}`;
  return `${who} not joined yet. You can start without them.`;
}

export type RoomPhase = "lobby" | "live";

export type RoomProps = {
  readonly title: string;
  /** The episode's name, when the title is its show. */
  readonly subtitle?: string;
  /** What the title is, such as Movie, 2024, 2h 1m, PG-13. */
  readonly badges?: readonly string[];
  readonly posterUrl?: string;
  readonly backdropUrl?: string;
  readonly people: readonly PersonView[];
  /** Plex lets only the host invite. */
  readonly isHost: boolean;
  /** The others watch already, so Start is Join, which leads to where they are. */
  readonly hasStarted?: boolean;
  /** The room is there, and so is what this viewer would watch. */
  readonly canStart: boolean;
  readonly onStart: () => void;
  readonly onLeave: () => void;
  readonly link?: RoomLink;
  readonly onInviteFriends?: () => void;
};

/**
 * The Watch Together lobby: what will play, who is coming, and Start. As in Plex's own apps anybody
 * may start, nobody is waited for, and once the room plays everyone in the lobby goes along.
 */
export function Room(props: RoomProps) {
  const [first, ...rest] = props.badges ?? [];
  return (
    <section
      className="mpx-room mx-auto flex w-full max-w-5xl flex-col gap-6"
      data-phase="lobby"
      aria-label="Watch Together lobby"
    >
      <div className="relative isolate overflow-hidden rounded-2xl border shadow-sm">
        {props.backdropUrl ? (
          <img
            src={props.backdropUrl}
            alt=""
            className="absolute inset-0 -z-20 size-full object-cover"
          />
        ) : null}
        <div className="from-background via-background/40 absolute inset-0 -z-10 bg-linear-to-t to-transparent" />
        <div className="from-background via-background/80 to-background/30 absolute inset-0 -z-10 bg-linear-to-r" />

        <div className="flex flex-col gap-6 p-6 sm:flex-row sm:items-end sm:p-8">
          <div className="bg-muted ring-border flex aspect-2/3 w-28 shrink-0 items-center justify-center self-start overflow-hidden rounded-xl shadow-2xl ring-1 sm:w-40">
            {props.posterUrl ? (
              <img src={props.posterUrl} alt="" className="size-full object-cover" />
            ) : (
              <Play className="text-muted-foreground size-10" aria-hidden="true" />
            )}
          </div>

          <div className="flex min-w-0 flex-1 flex-col gap-3">
            <p className="text-muted-foreground flex items-center gap-2 text-sm font-medium">
              <Users className="size-4" aria-hidden="true" />
              Watch Together
            </p>
            <div className="flex min-w-0 flex-col gap-1">
              <h1 className="text-3xl font-semibold tracking-tight wrap-anywhere">{props.title}</h1>
              {props.subtitle ? (
                <p className="text-muted-foreground text-lg">{props.subtitle}</p>
              ) : null}
            </div>
            {first === undefined ? null : (
              <div className="flex flex-wrap items-center gap-2">
                <Badge variant="secondary">{first}</Badge>
                {rest.map((badge) => (
                  <Badge key={badge} variant="outline">
                    {badge}
                  </Badge>
                ))}
              </div>
            )}
            <p className="text-muted-foreground text-sm" role="status">
              {lobbyStatus(props.people, props.hasStarted === true)}
            </p>
            <div className="flex flex-wrap items-center gap-2 pt-1">
              {props.isHost && props.onInviteFriends ? (
                <Button
                  type="button"
                  variant="outline"
                  aria-label="Invite Friends"
                  onClick={props.onInviteFriends}
                >
                  <UserPlus />
                  Invite
                </Button>
              ) : null}
              {props.link ? <CopyLinkButton link={props.link} /> : null}
              <Button
                type="button"
                variant="outline"
                aria-label="Leave Room"
                onClick={props.onLeave}
              >
                <LogOut />
                Leave
              </Button>
              <Button type="button" disabled={!props.canStart} onClick={props.onStart}>
                <Play className="fill-current" />
                {props.hasStarted ? "Join" : "Start"}
              </Button>
            </div>
          </div>
        </div>
      </div>

      <Participants people={props.people} />
    </section>
  );
}
