/** The parts of a joined room this module needs: its ID and SyncPlay link. */
type RoomLink = {
  readonly room: { readonly id: string };
  readonly sync: { readonly isOpen: () => boolean; readonly close: () => void };
};

/**
 * What happens to a room when its page goes away. Going to another page from the lobby, where closing
 * the player leads, keeps the viewer in the room: the SyncPlay link, and so their seat, stays open.
 * Only an explicit Leave Room gives the seat up. At most one room is kept at a time.
 */
export type RoomLinks<R extends RoomLink> = {
  /** Leave Room was chosen: the next `exit` of this room leaves it. */
  readonly leave: (roomId: string) => void;
  /** The room's page is going away. `Left` closed the link; the caller tells Plex. */
  readonly exit: (joined: R) => "Left" | "Kept";
  /** Take back a kept room to reopen its page, if its link is still open. */
  readonly resume: (roomId: string) => R | undefined;
  /** Close a kept link without leaving the room: another room, or another account, takes over. */
  readonly drop: () => void;
};

export const RoomLinks = {
  make: <R extends RoomLink>(): RoomLinks<R> => {
    let kept: R | undefined;
    let leaving: string | undefined;
    const drop = () => {
      kept?.sync.close();
      kept = undefined;
    };
    return {
      leave: (roomId) => {
        leaving = roomId;
      },
      exit: (joined) => {
        const left = leaving === joined.room.id;
        leaving = undefined;
        if (left) {
          joined.sync.close();
          return "Left";
        }
        drop();
        kept = joined;
        return "Kept";
      },
      resume: (roomId) => {
        if (kept?.room.id !== roomId || !kept.sync.isOpen()) return undefined;
        const joined = kept;
        kept = undefined;
        return joined;
      },
      drop,
    };
  },
} as const;
