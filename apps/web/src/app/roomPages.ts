/** Starting, joining and reopening Watch Together rooms. */
import { Effect, Result } from "effect";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import { NextRoom } from "../client/nextRoom";
import { Problem } from "../client/problem";
import { Succession } from "../client/syncplay/succession";
import { type Room as RoomData, Together } from "../client/together";
import type { Account } from "./account";
import type { Ready } from "./catalogCache";
import type { Follows, OpenNext } from "./goingOn";
import { closedRoom } from "./linkProblems";
import type { Navigation } from "./navigation";
import type { Joined, Page, Turn } from "./page";
import { type Here, roomHere } from "./roomHere";
import type { RoomSeats } from "./roomSeats";
import { runCancellable, runResult } from "./run";
import type { Notices } from "./useNotice";
import type { PositionProbe } from "./Watch";

export function roomPages(
  { client, session, servers }: Ready,
  account: Account,
  page: Page,
  nav: Navigation,
  seats: RoomSeats,
  notices: Notices,
) {
  async function enter(
    room: RoomData,
    item: MediaItem,
    server: VerifiedServer,
    mode: "push" | "replace",
    turn: Turn,
  ) {
    const kept = seats.resume(room.id);
    if (kept) {
      const { sync, probe } = kept;
      nav.go(page.view, { kind: "Together", joined: { room, sync, item, probe, server } }, mode);
      return true;
    }
    const probe: PositionProbe = { current: () => undefined };
    const sync = await runResult(
      client.syncplay(session, room, { localPositionMs: () => probe.current() }),
    );
    if (turn.isOver()) {
      if (Result.isSuccess(sync)) sync.success.close();
      return false;
    }
    if (Result.isFailure(sync)) {
      page.setStatus(null);
      notices.say("Room", closedRoom(sync.failure));
      return false;
    }
    notices.settle("Room");
    const joined = { room, sync: sync.success, item, probe, server };
    nav.go(page.view, { kind: "Together", joined }, mode);
    return true;
  }

  return {
    /** Open a room this account is in; any failure says why and leaves the page as it was. */
    open: async (id: string, mode: "push" | "replace", turn: Turn = page.begin()) => {
      page.setStatus("Opening Watch Together room");
      const fail = (problem: Problem) => {
        if (turn.isOver()) return false;
        page.setStatus(null);
        notices.say("Room", problem);
        return false;
      };
      const room = await runResult(client.rooms.join(session, id));
      if (Result.isFailure(room)) return fail(closedRoom(room.failure));
      const source = room.success.sourceUri
        ? Together.parseSourceUri(room.success.sourceUri)
        : undefined;
      const isSource = (s: VerifiedServer) => s.machineIdentifier === source?.machineIdentifier;
      // Not connected (yet): it may be one that is still answering.
      const server = servers.find(isSource) ?? (await account.everyServer()).find(isSource);
      if (!source || !server)
        return fail(
          Problem.say(
            "This Watch Together room plays from a server that you are not connected to. Ask the host to share the server with you.",
          ),
        );
      const item = await runResult(client.item(server, source.key));
      if (Result.isFailure(item))
        return fail(
          Problem.of(item.failure, {
            before: `The room's title could not be opened on ${server.name}.`,
          }),
        );
      if (turn.isOver()) return false;
      return enter(room.success, item.success, server, mode, turn);
    },

    /** Start a room for `item` of `server`, with these friends invited. */
    start: async (item: MediaItem, users: readonly number[], server: VerifiedServer) => {
      const room = await runResult(
        client.rooms.create(session, {
          title: item.title,
          sourceUri: Together.sourceUri(server.machineIdentifier, item.key),
          ...(users.length > 0 ? { users } : {}),
        }),
      );
      if (Result.isFailure(room))
        return notices.say(
          "Room",
          Problem.of(room.failure, { before: "The room was not created." }),
        );
      await enter(room.success, item, server, "push", page.begin());
    },

    /**
     * Makes a room of what plays here alone, which goes on in it. Resolves to why it did not, and then
     * nothing has changed.
     */
    startHere: async (here: Here, server: VerifiedServer): Promise<Problem | undefined> => {
      const stays = () => {
        const stage = page.latestStage();
        return stage.kind === "Playing" && stage.item.ratingKey === here.item.ratingKey;
      };
      const place = () => (stays() ? here.place() : undefined);
      const joined = await roomHere(client, session, server, { ...here, place });
      if (joined === undefined) return undefined;
      if (Result.isFailure(joined)) return joined.failure;
      nav.go(page.view, { kind: "Together", joined: joined.success }, "replace");
      return undefined;
    },

    /**
     * Opens the room of the next episode for the people of `from`. They stay where they are until
     * it is entered, so a failure leaves them in a room that works.
     */
    openNext:
      (from: Joined): OpenNext =>
      async (next, why, signal) => {
        // Before anybody has left for the next one.
        const awaited = Succession.others(from.sync.seats().keys(), from.sync.username());
        const probe: PositionProbe = { current: () => undefined };
        const opened = await runCancellable(
          NextRoom.open(client, session, from, next, why).pipe(
            Effect.flatMap(({ room, leftOut }) =>
              client
                .syncplay(session, room, { localPositionMs: () => probe.current() })
                .pipe(Effect.map((sync) => ({ room, leftOut, sync }))),
            ),
          ),
          signal,
        );
        if (opened === undefined) return undefined;
        if (Result.isFailure(opened))
          return Result.fail(
            Problem.of(opened.failure, {
              before: "The next episode did not open for the room.",
              after: "You are still in this one. Press Play Now to try again.",
            }),
          );
        const { room, leftOut, sync } = opened.success;
        return Result.succeed((quality) => {
          const follows: Follows = {
            awaited,
            leftOut,
            ...(quality === undefined ? {} : { quality }),
          };
          const joined = { room, sync, item: next, probe, server: from.server, follows };
          nav.go(page.view, { kind: "Together", joined }, "replace");
          seats.goneOn(from.room.id);
        });
      },
  };
}

export type RoomPages = ReturnType<typeof roomPages>;
