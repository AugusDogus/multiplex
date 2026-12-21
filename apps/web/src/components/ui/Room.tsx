import { type CSSProperties, type FormEvent, useEffect, useState } from "react";
import type { ChatMessage, Reaction } from "../../client/syncplay/social";
import { PlayerIcon } from "./PlayerIcon";
import { MultiplexLimits } from "./tokens";

export type SeatView = {
  readonly name: string;
  readonly host: boolean;
  readonly you: boolean;
  /** `null` until the viewer has said either way. */
  readonly ready: boolean | null;
};

/** Reaction names on the wire, glyphs on screen. */
const ReactionGlyphs = {
  popcorn: "🍿",
  laugh: "😂",
  heart: "❤️",
  wow: "😮",
  clap: "👏",
} as const;
export type ReactionName = keyof typeof ReactionGlyphs;
const isReactionName = (name: string): name is ReactionName => Object.hasOwn(ReactionGlyphs, name);
const reactionNames = Object.keys(ReactionGlyphs).filter(isReactionName);
/** Unknown names from newer clients render as their raw text rather than disappearing. */
const glyph = (emoji: string) => (isReactionName(emoji) ? ReactionGlyphs[emoji] : emoji);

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

export type Burst = { readonly key: string; readonly reaction: Reaction };

type Vars<K extends string> = CSSProperties & Record<`--${K}`, number>;
const slotStyle = (slot: number): Vars<"slot"> => ({ "--slot": slot });
const particleStyle = (i: number): Vars<"i" | "n"> => ({
  "--i": i,
  "--n": MultiplexLimits.reactionParticles,
});

/** Particle bursts, at most `reactionMaxConcurrent` at once. Calls `onDone` when one finishes. */
export function ReactionBursts(props: {
  readonly bursts: readonly Burst[];
  readonly onDone: (key: string) => void;
}) {
  const live = props.bursts.slice(-MultiplexLimits.reactionMaxConcurrent);
  return (
    <div className="mpx-bursts" aria-live="polite">
      {live.map((burst, slot) => (
        <span
          key={burst.key}
          className="mpx-burst"
          style={slotStyle(slot)}
          onAnimationEnd={(event) => {
            if (event.target === event.currentTarget) props.onDone(burst.key);
          }}
        >
          <span className="mpx-visually-hidden">
            {burst.reaction.author} reacted {burst.reaction.emoji}
          </span>
          {Array.from({ length: MultiplexLimits.reactionParticles }, (_, i) => (
            <span
              key={i}
              aria-hidden="true"
              className="mpx-burst__particle"
              style={particleStyle(i)}
            >
              {glyph(burst.reaction.emoji)}
            </span>
          ))}
        </span>
      ))}
    </div>
  );
}

export function ReactionPicker(props: { readonly onReact: (emoji: ReactionName) => void }) {
  return (
    <div className="mpx-reaction-picker" role="group" aria-label="Send a reaction">
      {reactionNames.map((name) => (
        <button
          key={name}
          type="button"
          className="mpx-icon-button"
          aria-label={name}
          onClick={() => props.onReact(name)}
        >
          {ReactionGlyphs[name]}
        </button>
      ))}
    </div>
  );
}

function ChatDrawer(props: {
  readonly messages: readonly ChatMessage[];
  readonly you: string;
  readonly onSend: (body: string) => void;
}) {
  const [draft, setDraft] = useState("");
  function submit(event: FormEvent) {
    event.preventDefault();
    const body = draft.trim();
    if (!body) return;
    props.onSend(body);
    setDraft("");
  }
  return (
    <aside className="mpx-chat" aria-label="Room chat">
      <ol className="mpx-chat__log" aria-live="polite">
        {props.messages.slice(-MultiplexLimits.chatMaxMessages).map((m) => (
          <li key={m.id} className="mpx-chat__message" data-you={m.author === props.you}>
            <span className="mpx-chat__author">{m.author}</span>
            <span className="mpx-chat__body">{m.body}</span>
          </li>
        ))}
      </ol>
      <form className="mpx-chat__composer" onSubmit={submit}>
        <input
          className="mpx-input"
          value={draft}
          onChange={(e) => setDraft(e.target.value)}
          placeholder="Say something"
          aria-label="Message"
          maxLength={500}
        />
        <button
          type="submit"
          className="mpx-button"
          data-variant="primary"
          disabled={!draft.trim()}
        >
          Send
        </button>
      </form>
    </aside>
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
  readonly phase: RoomPhase;
  readonly seats: readonly SeatView[];
  readonly you: string;
  readonly isHost: boolean;
  readonly messages: readonly ChatMessage[];
  readonly bursts: readonly Burst[];
  readonly chatOpen: boolean;
  readonly onReady: (ready: boolean) => void;
  readonly onStart: () => void;
  readonly onSend: (body: string) => void;
  readonly onBurstDone: (key: string) => void;
  readonly onLeave: () => void;
  /** Offered in the lobby so the host can share the room in one click. */
  readonly invite?: RoomInvite;
};

/**
 * Watch Together. In the lobby: seats, ready toggle and the host's Start, which unlocks once
 * everyone present is ready. Live: seats, chat drawer and reaction bursts over the player.
 */
export function Room(props: RoomProps) {
  const me = props.seats.find((s) => s.you);
  const everyoneReady = props.seats.length > 0 && props.seats.every((s) => s.ready === true);
  if (props.phase === "lobby")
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
        <ChatDrawer messages={props.messages} you={props.you} onSend={props.onSend} />
      </div>
    );
  return (
    <div className="mpx-room" data-phase="live">
      <ReactionBursts bursts={props.bursts} onDone={props.onBurstDone} />
      {props.chatOpen ? (
        <ChatDrawer messages={props.messages} you={props.you} onSend={props.onSend} />
      ) : null}
    </div>
  );
}
