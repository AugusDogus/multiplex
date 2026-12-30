import { useEffect, useMemo, useRef, useState } from "react";
import type { Session } from "../client/auth";
import { Arbiter, type ArbiterAction } from "../client/syncplay/arbiter";
import { SeatName } from "../client/syncplay/seatName";
import type { SyncPlaySession } from "../client/syncplay/session";
import { hostId, type Room } from "../client/together";
import { DriftStatus, type RoomPhase, type SeatView, type SyncCommand } from "../components/ui";

export type RoomView = {
  readonly phase: RoomPhase;
  readonly seats: readonly SeatView[];
  readonly command: SyncCommand | undefined;
  readonly drift: DriftStatus;
  readonly connected: boolean;
  readonly isHost: boolean;
  /** Has a player that opens now go to where the room is. */
  readonly follow: () => void;
};

/** React view of one SyncPlay session. Only remote decisions become player commands. */
export function useRoom(
  sync: SyncPlaySession,
  room: Room,
  session: Session,
  /** Everyone invited, also after the room was opened, to name the seats by. */
  members: Room["users"],
): RoomView {
  const seq = useRef(0);
  const host = room.users.find((user) => user.id === hostId(room));
  const isHost = hostId(room) === session.user.id;
  // Seats without an account in their name leave a guest the name the room lists for the host.
  const hostName = isHost ? session.user.username : host?.title;
  const [seats, setSeats] = useState(() => sync.seats());
  const [live, setLive] = useState(() => sync.hasAuthoritativeState());
  const [connected, setConnected] = useState(() => sync.isOpen());
  const [drift, setDrift] = useState<DriftStatus>({ kind: "InSync" });
  const [command, setCommand] = useState<SyncCommand | undefined>(() => whereItIs(sync, 0));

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
            // state (for example Start, pressed in the lobby).
            const { state, action } = event.step;
            const carryOut = (next: ArbiterAction) => {
              seq.current += 1;
              const { commandId, paused, positionMs, lastUpdateMs: atMs } = state;
              setCommand({ seq: seq.current, commandId, positionMs, atMs, paused, action: next });
            };
            if (action.kind === "broadcast") return carryOut({ kind: "none" });
            // A player that loads has no drift to show, and nothing to nudge.
            if (event.playerMs === undefined && action.kind !== "hard_seek") return;
            setDrift(DriftStatus.fromAction(action));
            // Heartbeats and in-sync updates need no player change; pause flips always hard-seek.
            if (action.kind !== "none") carryOut(action);
            return;
          }
          case "Closed":
            return setConnected(sync.isOpen());
          default:
            return;
        }
      }),
    [sync],
  );

  const username = sync.username();
  const seatViews = useMemo(
    () =>
      Array.from(seats.values(), (seat) => ({
        name: SeatName.shown(seat.username, members),
        you: seat.username === username,
        host:
          (hostName !== undefined && SeatName.same(seat.username, hostName)) ||
          SeatName.account(seat.username) === hostId(room),
        ready: seat.isReady,
      })),
    [seats, username, hostName, room, members],
  );

  return {
    phase: live ? "live" : "lobby",
    seats: seatViews,
    command,
    drift,
    connected,
    isHost,
    follow: () => {
      seq.current += 1;
      setCommand(whereItIs(sync, seq.current));
    },
  };
}

/**
 * Joining a room already in progress: jump straight to where the room is. Live rooms send
 * counter-only State frames, so `commandId` can be 0 for a room already playing.
 */
function whereItIs(sync: SyncPlaySession, seq: number): SyncCommand | undefined {
  if (!sync.hasAuthoritativeState()) return undefined;
  const state = sync.state();
  const { commandId, paused } = state;
  const atMs = Date.now();
  const positionMs = Arbiter.positionAt(state, atMs);
  const action = { kind: "hard_seek", driftMs: 0, positionMs } as const;
  return { seq, commandId, positionMs, atMs, paused, action };
}
