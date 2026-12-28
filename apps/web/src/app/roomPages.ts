/** Starting, joining and reopening Watch Together rooms. */
import { Result } from "effect";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import { Problem } from "../client/problem";
import { type Room as RoomData, Together } from "../client/together";
import type { Account } from "./account";
import type { Ready } from "./catalogCache";
import { closedRoom } from "./linkProblems";
import type { Navigation } from "./navigation";
import type { Page, Turn } from "./page";
import type { RoomSeats } from "./roomSeats";
import { runResult } from "./run";
import type { Notices } from "./useNotice";
import type { PositionProbe } from "./Watch";

export function roomPages(
  { client, session, catalog, servers }: Ready,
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
      nav.go(page.view, { kind: "Together", joined: { ...kept, room, item, server } }, mode);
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

    /** Start a room for `item`, with these friends invited. */
    start: async (item: MediaItem, users: readonly number[]) => {
      const { server } = catalog;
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
  };
}

export type RoomPages = ReturnType<typeof roomPages>;
