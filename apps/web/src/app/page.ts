/** What is on screen: the page, what is open over it, and what is under way. */
import { useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { Channel, MediaItem } from "../client/library";
import type { Problem } from "../client/problem";
import type { SyncPlaySession } from "../client/syncplay/session";
import type { Room as RoomData } from "../client/together";
import { currentRoute } from "./addressBar";
import type { Follows } from "./goingOn";
import type { Route } from "./router";
import type { Planned, PositionProbe } from "./Watch";

export type Joined = {
  readonly room: RoomData;
  readonly sync: SyncPlaySession;
  readonly item: MediaItem;
  readonly probe: PositionProbe;
  /** The server the room's item plays from; may differ from the one being browsed. */
  readonly server: VerifiedServer;
  /** Set when this seat came here with the others, from the episode before. */
  readonly follows?: Follows;
};

/** The page under any item, player or room. */
export type View = Exclude<Route, { readonly kind: "Item" | "Watch" | "Room" }>;

/** The player, which opens at once: the server may take a while to make the stream. */
export type PlayerStage = {
  readonly kind: "Playing";
  /** As it was listed. The stream comes with everything the server knows. */
  readonly item: MediaItem;
  /** Set when this is a channel. */
  readonly channel?: Channel;
  readonly stream:
    | { readonly kind: "Opening" }
    | { readonly kind: "Failed"; readonly problem: Problem; readonly retry: () => Promise<void> }
    | { readonly kind: "Open"; readonly planned: Planned };
};

/** What sits over the view and has its own address (`/item`, `/watch`, `/room`). */
export type Stage =
  | { readonly kind: "None" }
  /** An item that an address names by its number, until the server has said what it is. */
  | { readonly kind: "Opening"; readonly ratingKey: string }
  | { readonly kind: "Details"; readonly item: MediaItem }
  /** A photo in the whole window. Its album, or the list it is in, stays as it was behind it. */
  | {
      readonly kind: "Photo";
      readonly photo: MediaItem;
      readonly list?: readonly MediaItem[] | undefined;
      readonly behind?: MediaItem | undefined;
    }
  | PlayerStage
  /** The whole window for the music that plays; it goes on when this closes. */
  | { readonly kind: "Listening"; readonly ratingKey: string }
  | { readonly kind: "Together"; readonly joined: Joined };

/** Panels without an address: they open over whatever page is showing. */
export type Modal =
  | { readonly kind: "None" }
  | { readonly kind: "Palette" }
  | { readonly kind: "Shortcuts" }
  | { readonly kind: "Invite"; readonly item: MediaItem }
  | { readonly kind: "Info"; readonly item: MediaItem }
  | { readonly kind: "Playlist"; readonly item: MediaItem };

export const home: View = { kind: "Home" };
export const idle: Stage = { kind: "None" };
export const closed: Modal = { kind: "None" };

/** The view a route is drawn over: its own destination, else Home. */
export function viewOf(route: Route | undefined): View {
  if (
    route === undefined ||
    route.kind === "Item" ||
    route.kind === "Watch" ||
    route.kind === "Room"
  )
    return home;
  return route;
}

/** What an address opens over its view before anything is known about it. */
function openingOf(route: Route | undefined): Stage {
  return route?.kind === "Item" ? { kind: "Opening", ratingKey: route.ratingKey } : idle;
}

export function routeOf(view: View, stage: Stage): Route {
  switch (stage.kind) {
    case "Opening":
      return { kind: "Item", ratingKey: stage.ratingKey };
    case "Details":
      return { kind: "Item", ratingKey: stage.item.ratingKey };
    case "Photo":
      return { kind: "Item", ratingKey: stage.photo.ratingKey };
    case "Playing":
      return { kind: "Watch", ratingKey: stage.item.ratingKey };
    case "Listening":
      return { kind: "Watch", ratingKey: stage.ratingKey };
    case "Together":
      return { kind: "Room", roomId: stage.joined.room.id };
    case "None":
      return view;
  }
}

/** Something the viewer asked for. It is over once they ask for anything else. */
export type Turn = { readonly isOver: () => boolean };

export function usePage() {
  const [view, setView] = useState<View>(() => viewOf(currentRoute()));
  const [stage, setStage] = useState<Stage>(() => openingOf(currentRoute()));
  const [modal, setModal] = useState<Modal>(closed);
  const [status, setStatus] = useState<string | null>(null);
  const latestStage = useRef(stage);
  latestStage.current = stage;
  const turns = useRef(0);
  const [seen] = useState(() => new Map<string, MediaItem>());

  function begin(): Turn {
    const turn = ++turns.current;
    return { isOver: () => turn !== turns.current };
  }

  function cover(next: Stage) {
    latestStage.current = next;
    setStage(next);
    setModal(closed);
  }

  return {
    view,
    stage,
    modal,
    /** What is under way, for the spinner in the header. */
    status,
    /** The stage right now, for an answer that arrives after the page may have changed. */
    latestStage: () => latestStage.current,
    /** Items seen in this tab by rating key, so Back and Forward reopen them without a fetch. */
    seen,
    setView,
    setModal,
    closeModal: () => setModal(closed),
    setStatus,
    /** The viewer asks for something new: whatever they asked for before is over. */
    begin,
    /** Shows a view and a stage together. Nothing is under way any more. */
    place: (to: View, over: Stage) => {
      cover(over);
      setView(to);
      setStatus(null);
    },
    /** Closes everything over the view. */
    uncover: () => cover(idle),
    /** Whatever was still opening must not land any more. */
    abandon: () => {
      begin();
      setStatus(null);
    },
  };
}
export type Page = ReturnType<typeof usePage>;
