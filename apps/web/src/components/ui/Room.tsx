import { useEffect, useState } from "react";
import { PlayerIcon } from "./PlayerIcon";
import { MultiplexLimits } from "./tokens";

export type SeatView = {
  readonly name: string;
  readonly host: boolean;
  readonly you: boolean;
  /** `null` until the viewer has said either way. */
  readonly ready: boolean | null;
};

export function SeatDots(props: { readonly seats: readonly SeatView[] }) {
  const shown = props.seats.slice(0, MultiplexLimits.seatsMax);
  return (
    <span className="mpx-seat-dots" role="img" aria-label={`${props.seats.length} in room`}>
      {shown.map((seat) => (
        <span
          key={seat.name}
          className="mpx-seat-dot"
          data-host={seat.host}
          data-ready={seat.ready === true}
        />
      ))}
    </span>
  );
}

function SeatRow(props: { readonly seats: readonly SeatView[] }) {
  return (
    <ul className="mpx-room__seats" aria-label="Seats">
      {props.seats.slice(0, MultiplexLimits.seatsMax).map((seat) => (
        <li
          key={seat.name}
          className="mpx-seat"
          data-host={seat.host}
          data-ready={seat.ready === true}
        >
          <span className="mpx-seat__avatar" aria-hidden="true">
            {seat.name.slice(0, 1).toUpperCase()}
          </span>
          <span className="mpx-seat__name">
            {seat.name}
            {seat.you ? " (you)" : ""}
          </span>
          <span className="mpx-seat__state">
            {seat.host ? "Host · " : ""}
            {seat.ready === true ? "Ready" : "Not ready"}
          </span>
        </li>
      ))}
    </ul>
  );
}

export type CopyOutcome = "Copied" | "Failed";

/** The room's shareable link and how to put it on the clipboard. */
type RoomInvite = {
  readonly url: string;
  readonly copy: () => Promise<CopyOutcome>;
};

/** How long `Copied` (and its toast) stays up; a failure toast stays three times as long. */
const copiedMs = 2000;

type CopyState =
  | { readonly kind: "Idle" }
  | { readonly kind: "Copied"; readonly at: number }
  | { readonly kind: "Failed"; readonly at: number };

/**
 * One-click invite: the button itself flips to `Copied` and a toast confirms it, without
 * blocking anything. Both labels share one grid cell so the button never changes width.
 */
function InviteButton(props: { readonly invite: RoomInvite }) {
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
        className="mpx-button mpx-copy"
        data-variant="secondary"
        data-state={state.kind}
        onClick={async () => {
          const outcome = await props.invite.copy();
          setState({ kind: outcome, at: Date.now() });
        }}
      >
        <PlayerIcon name={copied ? "check" : "link"} small />
        <span className="mpx-copy__labels">
          <span aria-hidden={copied}>Copy invite link</span>
          <span aria-hidden={!copied}>Copied</span>
        </span>
      </button>
      {state.kind === "Idle" ? null : (
        <p key={state.at} className="mpx-toast" role="status" data-tone={state.kind}>
          {state.kind === "Copied" ? (
            <>
              <PlayerIcon name="check" small />
              Invite link copied
            </>
          ) : (
            <>
              The browser blocked copying. Share this link: <code>{props.invite.url}</code>
            </>
          )}
        </p>
      )}
    </>
  );
}

export type RoomPhase = "lobby" | "live";

export type RoomProps = {
  readonly title: string;
  readonly roomId: string;
  readonly seats: readonly SeatView[];
  readonly isHost: boolean;
  readonly onReady: (ready: boolean) => void;
  readonly onStart: () => void;
  readonly onLeave: () => void;
  /** Offered in the lobby so the host can share the room in one click. */
  readonly invite?: RoomInvite;
};

/**
 * Watch Together lobby: seats, ready toggle, the host's Start (which unlocks once everyone
 * present is ready), invite link and Leave. Once live, the player's seat dots and drift badge
 * carry the room.
 */
export function Room(props: RoomProps) {
  const me = props.seats.find((s) => s.you);
  const everyoneReady = props.seats.length > 0 && props.seats.every((s) => s.ready === true);
  return (
    <div className="mpx-room" data-phase="lobby">
      <div className="mpx-room__head">
        <p className="mpx-room__overline">Room {props.roomId}</p>
        {props.invite ? <InviteButton invite={props.invite} /> : null}
      </div>
      <h3 className="mpx-room__title">{props.title}</h3>
      <SeatRow seats={props.seats} />
      <div className="mpx-room__actions">
        <button
          type="button"
          className="mpx-button"
          data-variant="secondary"
          aria-pressed={me?.ready === true}
          onClick={() => props.onReady(me?.ready !== true)}
        >
          {me?.ready === true ? "Not ready" : "I'm ready"}
        </button>
        {props.isHost ? (
          <button
            type="button"
            className="mpx-button"
            data-variant="primary"
            disabled={!everyoneReady}
            onClick={props.onStart}
          >
            Start
          </button>
        ) : (
          <span className="mpx-room__hint">Waiting for the host to start</span>
        )}
        <button type="button" className="mpx-button" data-variant="ghost" onClick={props.onLeave}>
          Leave
        </button>
      </div>
    </div>
  );
}
