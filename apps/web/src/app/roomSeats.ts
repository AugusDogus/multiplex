/** The viewer's seat in a Watch Together room, which can outlive the room's page. */
import { Result } from "effect";
import { useEffect, useState } from "react";
import { type Described, Problem } from "../client/problem";
import type { Ready } from "./catalogCache";
import type { Joined, Stage } from "./page";
import { RoomLinks } from "./roomLinks";
import { runResult } from "./run";
import type { Notices } from "./useNotice";

export function useRoomSeats({ client, session }: Ready, notices: Notices) {
  /** The room whose page was closed without leaving it, still seated over SyncPlay. */
  const [links] = useState(() => RoomLinks.make<Joined>());
  /** Grows when this account's rooms may have changed, so room lists read them again. */
  const [revision, setRevision] = useState(0);
  // Another account, or none, does not keep this one's seat.
  useEffect(() => links.drop, [links]);

  /** Plex or SyncPlay answered a room change: say so if it failed, and read the rooms again. */
  function changed(
    result: Result.Result<void, Described>,
    before = "The room did not hear that you left.",
  ) {
    if (Result.isFailure(result)) notices.say("Room", Problem.of(result.failure, { before }));
    setRevision((n) => n + 1);
  }

  /**
   * End what a stage held that outlives its page. A closed room keeps its seat, shown as
   * buffering because nothing plays here now; Leave Room gives the seat up for good.
   */
  function moveOn(previous: Stage, next: Stage) {
    if (previous.kind === "Together" && !isRoom(next, previous.joined.room.id)) {
      const { room, sync } = previous.joined;
      if (links.exit(previous.joined) === "Left")
        void runResult(client.rooms.leave(session, room.id)).then((result) => changed(result));
      else if (sync.isOpen())
        void runResult(sync.setReady(false)).then((result) => changed(result));
      else setRevision((n) => n + 1);
    }
    // One room at a time: opening another closes the kept link, but its room stays on Home.
    if (next.kind === "Together") links.drop();
  }

  /** Takes this account out of a room that is not on screen. Resolves to whether it is out. */
  async function remove(roomId: string) {
    const result = await runResult(client.rooms.leave(session, roomId));
    if (Result.isFailure(result)) {
      notices.say(
        "Room",
        Problem.of(result.failure, {
          before: "The room was not removed.",
        }),
      );
      return false;
    }
    links.resume(roomId)?.sync.close();
    notices.tell("Room", "You left the room");
    setRevision((n) => n + 1);
    return true;
  }

  return {
    revision,
    remove,
    moveOn,
    /** Leave Room was chosen: the page that closes next gives the seat up. */
    leave: links.leave,
    /** This seat has gone on to the room of the next episode, and gives up the one before. */
    goneOn: (roomId: string) =>
      void runResult(client.rooms.leave(session, roomId)).then((result) =>
        changed(result, "The room of the last episode is still in your list."),
      ),
    /** Takes back a seat that was kept, if its link is still open. */
    resume: links.resume,
  };
}

export type RoomSeats = ReturnType<typeof useRoomSeats>;

/** Whether `stage` is the page of this room. */
export const isRoom = (stage: Stage, roomId: string) =>
  stage.kind === "Together" && stage.joined.room.id === roomId;
