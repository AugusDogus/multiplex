/** What the others in a room just did, told from what SyncPlay sends. */
import { Arbiter, type ArbiterState } from "./arbiter";
import type { Seat, SyncPlayEvent, SyncPlaySession } from "./session";

/** Somebody in the room, with all their devices taken together. */
export type RoomPerson = { readonly key: string; readonly name: string; readonly you: boolean };

export type RoomNews = { readonly who: RoomPerson } & (
  | { readonly kind: "Paused" | "Resumed" | "Joined" | "Left" }
  | { readonly kind: "Jumped"; readonly toMs: number }
);

/** Whoever is seen this soon after connecting was in the room before, as in version 1. */
const alreadyHereMs = 5_000;

/** A change that moves the room by less than this is no jump: players are never exactly together. */
const jumpMs = 1_000;

type Presence = {
  readonly who: RoomPerson;
  /** Whether they have been watching. Buffering afterwards is no news, only leaving is. */
  readonly hasWatched: boolean;
  /** Here from the start, so that their player gets ready is no news either. */
  readonly isFirst: boolean;
};

export const RoomNews = {
  /**
   * Hears every event of a session and answers with what is news in it. `person` names a seat, and
   * `isWatching` says whether this viewer watches along: what happens before belongs to the start.
   */
  listener: (options: {
    readonly sync: Pick<SyncPlaySession, "state" | "seats" | "hasAuthoritativeState">;
    readonly person: (username: string | null) => RoomPerson;
    readonly isWatching: () => boolean;
    /** Whether everybody is going on to another room now: coming and going is no news then. */
    readonly isMoving?: () => boolean;
    readonly now?: () => number;
  }) => {
    const { sync, person, isWatching } = options;
    const now = options.now ?? Date.now;
    const isMoving = options.isMoving ?? (() => false);
    let before: ArbiterState = sync.state();
    let hadStarted = sync.hasAuthoritativeState();
    let connectedAt = now();
    /** The room says where it is right after connecting, which nobody just did. */
    let isReplay = false;
    let present: ReadonlyMap<string, Presence> = new Map();

    function changeOf({ step, setBy }: Extract<SyncPlayEvent, { kind: "Playback" }>) {
      const was = before;
      const isNews = hadStarted && !isReplay;
      before = step.state;
      hadStarted = sync.hasAuthoritativeState();
      isReplay = false;
      // Only a new command is somebody's doing. The ticks between them correct the player.
      if (!isNews || !step.accepted || step.state.commandId <= was.commandId) return [];
      const who = person(setBy);
      if (step.action.kind === "broadcast" || who.you) return [];
      const { paused, positionMs, lastUpdateMs } = step.state;
      // Our own apps mark every command as a seek, so that says nothing.
      if (paused !== was.paused) return [{ kind: paused ? "Paused" : "Resumed", who } as const];
      const isJump = Math.abs(positionMs - Arbiter.positionAt(was, lastUpdateMs)) >= jumpMs;
      return isJump ? [{ kind: "Jumped", who, toMs: positionMs } as const] : [];
    }

    function presenceOf(seats: ReadonlyMap<string, Seat>): readonly RoomNews[] {
      const next = new Map<string, Presence>();
      for (const { username, isReady } of seats.values()) {
        const who = person(username);
        if (who.you) continue;
        const known = next.get(who.key) ??
          present.get(who.key) ?? {
            hasWatched: false,
            isFirst: !isWatching() || isMoving() || now() - connectedAt < alreadyHereMs,
          };
        next.set(who.key, {
          who,
          hasWatched: known.hasWatched || isReady === true,
          isFirst: known.isFirst,
        });
      }
      const joined = Array.from(next.values()).filter(
        ({ who, hasWatched, isFirst }) =>
          hasWatched && !isFirst && present.get(who.key)?.hasWatched !== true,
      );
      const left = Array.from(present.values()).filter(
        ({ who, hasWatched }) => hasWatched && !isMoving() && !next.has(who.key),
      );
      present = next;
      return [
        ...left.map(({ who }) => ({ kind: "Left", who }) as const),
        ...joined.map(({ who }) => ({ kind: "Joined", who }) as const),
      ];
    }
    presenceOf(sync.seats());

    return (event: SyncPlayEvent): readonly RoomNews[] => {
      switch (event.kind) {
        case "Welcome":
          connectedAt = now();
          isReplay = true;
          return [];
        case "Playback":
          return changeOf(event).filter(isWatching);
        case "Seats":
          return presenceOf(event.seats).filter(isWatching);
        default:
          return [];
      }
    };
  },
} as const;
