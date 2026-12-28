/** The viewer's seat in a Watch Together room, which can outlive the room's page. */
import { Result } from "effect";
import { useEffect, useState } from "react";
import { type Described, Problem } from "../client/problem";
import { hostId } from "../client/together";
import type { Ready } from "./catalogCache";
import type { Joined, Stage } from "./page";
import { RoomLinks } from "./roomLinks";
import { runResult } from "./run";
import type { Notices } from "./useNotice";

export function useRoomSeats({ client, session }: Ready, notices: Notices) {
  /** The room whose player was closed without leaving it, still seated over SyncPlay. */
  const [links] = useState(() => RoomLinks.make<Joined>());
  /** Grows when this account's rooms may have changed, so room lists read them again. */
  const [revision, setRevision] = useState(0);
  // Another account, or none, does not keep this one's seat.
  useEffect(() => links.drop, [links]);

  /** Plex or SyncPlay answered a room change: say so if it failed, and read the rooms again. */
  function changed(result: Result.Result<void, Described>) {
    if (Result.isFailure(result))
      notices.say(
        "Room",
        Problem.of(result.failure, { before: "The room did not hear that you left." }),
      );
    setRevision((n) => n + 1);
  }

  /**
   * End what a stage held that outlives its page. A closed room player keeps its seat, shown as
   * buffering because nothing plays here now; Leave Room gives the seat up (a host's room ends).
   */
  function moveOn(previous: Stage, next: Stage) {
    if (previous.kind === "Together" && !isRoom(next, previous.joined.room.id)) {
      const { room, sync } = previous.joined;
      if (links.exit(previous.joined) === "Left")
        void runResult(
          hostId(room) === session.user.id
            ? client.rooms.remove(session, room.id)
            : client.rooms.leave(session, room.id),
        ).then(changed);
      else if (sync.isOpen()) void runResult(sync.setReady(false)).then(changed);
      else setRevision((n) => n + 1);
    }
    // One room at a time: opening another closes the kept link, but its room stays on Home.
    if (next.kind === "Together") links.drop();
  }

  return {
    revision,
    moveOn,
    /** Leave Room was chosen: the page that closes next gives the seat up. */
    leave: links.leave,
    /** Takes back a seat that was kept, if its link is still open. */
    resume: links.resume,
  };
}

export type RoomSeats = ReturnType<typeof useRoomSeats>;

/** Whether `stage` is the page of this room. */
export const isRoom = (stage: Stage, roomId: string) =>
  stage.kind === "Together" && stage.joined.room.id === roomId;
