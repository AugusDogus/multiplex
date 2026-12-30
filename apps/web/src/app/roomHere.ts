/** Making a room of a title that already plays, without stopping it until its room is there. */
import type { Effect } from "effect";
import { Result } from "effect";
import type { Session } from "../client/auth";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import type { Described } from "../client/problem";
import { Problem } from "../client/problem";
import { Together } from "../client/together";
import type { Joined } from "./page";
import { runResult } from "./run";
import type { Planned, Resume } from "./Watch";

/** What plays, for its player to go on with in the room. */
export type Here = {
  readonly item: MediaItem;
  readonly users: readonly number[];
  /** Where the player is, and whether it plays; unset once it has closed or gone on to something else. */
  readonly place: () => Resume | undefined;
  /** The same stream once more, from `atSeconds`: the room has a player of its own. */
  readonly plan: (atSeconds: number) => Effect.Effect<Planned, Described>;
  /** Called once the room takes over: the player here is done, and must not say that the title is. */
  readonly handOver: () => void;
};

/**
 * Resolves to the seat to go on in, or to why there is none. Then no room is left behind, and the title
 * plays on alone. Resolves to nothing when the viewer has gone elsewhere meanwhile.
 */
export async function roomHere(
  client: WebClient,
  session: Session,
  server: VerifiedServer,
  here: Here,
): Promise<Result.Result<Joined, Problem> | undefined> {
  const { item } = here;
  const made = await runResult(
    client.rooms.create(session, {
      title: item.title,
      sourceUri: Together.sourceUri(server.machineIdentifier, item.key),
      ...(here.users.length > 0 ? { users: here.users } : {}),
    }),
  );
  if (Result.isFailure(made))
    return Result.fail(Problem.of(made.failure, { before: "The room was not created." }));
  const room = made.success;
  const undo = () => void runResult(client.rooms.leave(session, room.id));
  const probe: Joined["probe"] = { current: () => undefined };
  const seat = await runResult(
    client.syncplay(session, room, { localPositionMs: () => probe.current() }),
  );
  if (Result.isFailure(seat)) {
    undo();
    const { detail, message } = seat.failure;
    return Result.fail({
      text: "The room was not created, because Watch Together did not answer. Try again in a moment.",
      details: detail ?? message,
    });
  }
  const sync = seat.success;
  const giveUp = () => {
    sync.close();
    undo();
  };
  const planned = await runResult(here.plan(here.place()?.atSeconds ?? 0));
  const resume = here.place();
  if (resume === undefined) {
    giveUp();
    return undefined;
  }
  if (Result.isFailure(planned)) {
    giveUp();
    return Result.fail(Problem.of(planned.failure, { before: "The room was not created." }));
  }
  here.handOver();
  const goesOn = { planned: planned.success, resume };
  return Result.succeed({ room, sync, item: planned.success.item, probe, server, goesOn });
}
