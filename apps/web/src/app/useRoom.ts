import { useEffect, useMemo, useRef, useState } from "react";
import type { Session } from "../client/auth";
import { Arbiter } from "../client/syncplay/arbiter";
import type { SyncPlaySession } from "../client/syncplay/session";
import type { Room } from "../client/together";
import {
  type Burst,
  DriftStatus,
  MultiplexLimits,
  type RoomPhase,
  type SeatView,
  type SyncCommand,
} from "../components/ui";

export type RoomView = {
  readonly phase: RoomPhase;
  readonly seats: readonly SeatView[];
  readonly messages: ReturnType<SyncPlaySession["chat"]>;
  readonly bursts: readonly Burst[];
  readonly command: SyncCommand | undefined;
  readonly drift: DriftStatus;
  readonly connected: boolean;
  readonly isHost: boolean;
  readonly removeBurst: (key: string) => void;
};

/** React view of one SyncPlay session. Only remote decisions become player commands. */
export function useRoom(sync: SyncPlaySession, room: Room, session: Session): RoomView {
  const seq = useRef(0);
  const isHost = room.users[0]?.id === session.user.id;
  const [seats, setSeats] = useState(() => sync.seats());
  const [live, setLive] = useState(() => sync.hasAuthoritativeState());
  const [messages, setMessages] = useState(() => sync.chat());
  const [bursts, setBursts] = useState<readonly Burst[]>([]);
  const [connected, setConnected] = useState(() => sync.isOpen());
  const [drift, setDrift] = useState<DriftStatus>({ kind: "InSync" });
  const [command, setCommand] = useState<SyncCommand | undefined>(() => {
    const state = sync.state();
    // Joining a room already in progress: jump straight to where the room is. Live rooms send
    // counter-only State frames, so `commandId` can be 0 for a room already playing.
    return sync.hasAuthoritativeState()
      ? {
          seq: 0,
          paused: state.paused,
          action: {
            kind: "hard_seek",
            driftMs: 0,
            positionMs: Arbiter.positionAt(state, Date.now()),
          },
        }
      : undefined;
  });

  useEffect(
    () =>
      sync.subscribe((event) => {
        switch (event.kind) {
          case "Seats":
            return setSeats(event.seats);
          case "Playback": {
            setLive(sync.hasAuthoritativeState());
            setConnected(true);
            // Our own command: the player already moved, but it must still adopt the paused
            // state (for example the host's Start, issued from the lobby).
            const action =
              event.step.action.kind === "broadcast"
                ? { kind: "none" as const }
                : event.step.action;
            if (event.step.action.kind === "broadcast") {
              seq.current += 1;
              return setCommand({ seq: seq.current, paused: event.step.state.paused, action });
            }
            setDrift(DriftStatus.fromAction(action));
            // Heartbeats and in-sync updates need no player change; pause flips always hard-seek.
            if (action.kind === "none") return;
            seq.current += 1;
            return setCommand({ seq: seq.current, paused: event.step.state.paused, action });
          }
          case "Chat":
            return setMessages(sync.chat());
          case "Reaction":
            return setBursts((all) =>
              [...all, { key: event.reaction.id, reaction: event.reaction }].slice(
                -MultiplexLimits.reactionMaxConcurrent,
              ),
            );
          case "Closed":
            return setConnected(sync.isOpen());
          default:
            return;
        }
      }),
    [sync],
  );

  const seatViews = useMemo(
    () =>
      Array.from(seats.values(), (seat) => ({
        name: seat.username,
        you: seat.username === sync.username,
        host: isHost && seat.username === sync.username,
        ready: seat.isReady,
      })),
    [seats, sync.username, isHost],
  );

  return {
    phase: live ? "live" : "lobby",
    seats: seatViews,
    messages,
    bursts,
    command,
    drift,
    connected,
    isHost,
    removeBurst: (key) => setBursts((all) => all.filter((b) => b.key !== key)),
  };
}
