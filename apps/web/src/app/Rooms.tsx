/** The account's Watch Together rooms, on their own page and on Home. */
import { Result } from "effect";
import { Film, Link2, RotateCw, Users } from "lucide-react";
import { type FormEvent, memo, useEffect, useId, useMemo, useRef, useState } from "react";
import type { Session } from "../client/auth";
import type { VerifiedServer } from "../client/discovery";
import { Facts } from "../client/facts";
import type { WebClient } from "../client/index";
import { type Described, Problem } from "../client/problem";
import { type Room as RoomData, Together } from "../client/together";
import { Button } from "../components/ui/button";
import {
  Dialog,
  DialogDescription,
  DialogFooter,
  DialogHeader,
  DialogPanel,
  DialogPopup,
  DialogTitle,
} from "../components/ui/dialog";
import { Input } from "../components/ui/input";
import { LoadFailed, ProblemText } from "../components/ui/problem";
import { Skeleton } from "../components/ui/skeleton";
import { RoomMenu } from "../components/v1/RoomMenu";
import { WatchTogetherRow } from "../components/v1/WatchTogetherRow";
import { cn } from "../lib/utils";
import { type BegunOn, useBegun } from "./begun";
import { BegunRow, Home, type HomeProps } from "./Home";
import { useHomeRefresh } from "./homeRefresh";
import { ListSkelly } from "./Loading";
import type { Servers } from "./OfServer";
import { HiddenHeading } from "./PageTitle";
import { Faces } from "./pictures";
import { RoomPoster, type RoomSource, useRoomTitle } from "./roomTitle";
import { Route } from "./router";
import { runResult } from "./run";

const noRooms: readonly RoomData[] = [];
const noneBegun: readonly BegunOn[] = [];

/** Memoized, so a dialog or notice over Home does not redraw it. */
export const HomeWithRooms = memo(function HomeWithRooms({
  client,
  session,
  servers,
  revision,
  onOpenRoom,
  onRemoveRoom,
  of,
  isShown,
  isLive,
  onLook,
  onRooms,
  onBegunElsewhere,
  ...props
}: Omit<HomeProps, "rooms" | "begun" | "isShown"> & {
  /** What cards of another server than Home's act with. */
  readonly of: Servers;
  /** Whether Home is on screen, with nothing over it. */
  readonly isShown: boolean;
  /** Whether the server has said what is on it, rather than the last visit. */
  readonly isLive: boolean;
  /** Looks for what was watched elsewhere on Home's server. */
  readonly onLook: () => void;
  /** Hears the rooms there are now, and what was begun on the other servers, for the next start. */
  readonly onRooms: (rooms: readonly RoomData[]) => void;
  readonly onBegunElsewhere: (others: readonly BegunOn[]) => void;
  readonly client: WebClient;
  /** The servers a room may play from. */
  readonly servers: readonly VerifiedServer[];
  readonly session: Session;
  /** Changes when the rooms should be read again. */
  readonly revision: number;
  readonly onOpenRoom: (id: string) => void;
  /** Resolves to whether this account is out of the room. */
  readonly onRemoveRoom: (id: string) => Promise<boolean>;
}) {
  const { catalog } = props;
  const { rooms = noRooms } = catalog;
  const heard = useRef(onRooms);
  heard.current = onRooms;
  useEffect(
    () =>
      watchRooms(client, session, (result) => {
        if (Result.isSuccess(result)) heard.current(result.success);
      }),
    [client, session, revision],
  );
  const begun = useBegun({
    client,
    own: { server: catalog.server, items: catalog.continueWatching },
    last: catalog.begunElsewhere ?? noneBegun,
    onOthers: onBegunElsewhere,
    servers,
    pinned: catalog.pinned,
    caches: of.caches,
    isShown,
  });
  useHomeRefresh(isShown && isLive, () => {
    onLook();
    begun.look();
  });
  const known = useMemo(() => {
    const items = [...catalog.continueWatching, ...catalog.libraries.flatMap((l) => l.items)];
    const { machineIdentifier } = catalog.server;
    return new Map(items.map((item) => [Together.sourceUri(machineIdentifier, item.key), item]));
  }, [catalog]);
  return (
    <>
      <HiddenHeading>Home</HiddenHeading>
      <Home
        {...props}
        isShown={isShown}
        begun={
          begun.row.length === 0 ? null : (
            <BegunRow row={begun.row} of={of} server={catalog.server} />
          )
        }
        rooms={
          rooms.length === 0 ? null : (
            <WatchTogetherRow
              rooms={rooms}
              source={{ client, servers }}
              knownTitle={(room) => known.get(room.sourceUri ?? "")}
              onOpenRoom={onOpenRoom}
              onRemoveRoom={onRemoveRoom}
            />
          )
        }
      />
    </>
  );
});

/** How often a room list on screen is read again. */
const roomRefreshMs = 10_000;

/**
 * Read the account's rooms now and then again while the tab is showing: friends open and close them,
 * and Plex sends nothing to say so. `onResult` hears about changes and failures only. Returns the
 * way to stop.
 */
function watchRooms(
  client: WebClient,
  session: Session,
  onResult: (result: Result.Result<readonly RoomData[], Described>) => void,
): () => void {
  let stopped = false;
  let shown: string | undefined;
  const read = () =>
    void runResult(client.rooms.list(session)).then((result) => {
      if (stopped) return;
      // The same rooms again are not news: the page around them would redraw for nothing.
      const rooms = Result.isSuccess(result) ? JSON.stringify(result.success) : undefined;
      if (rooms !== undefined && rooms === shown) return;
      shown = rooms;
      onResult(result);
    });
  const readIfShowing = () => {
    if (document.visibilityState === "visible") read();
  };
  read();
  const timer = window.setInterval(readIfShowing, roomRefreshMs);
  document.addEventListener("visibilitychange", readIfShowing);
  return () => {
    stopped = true;
    window.clearInterval(timer);
    document.removeEventListener("visibilitychange", readIfShowing);
  };
}

export function Rooms(props: {
  readonly client: WebClient;
  readonly session: Session;
  /** The servers a room may play from, for its poster. */
  readonly servers: readonly VerifiedServer[];
  /** Changes when the rooms should be read again. */
  readonly revision: number;
  readonly onOpen: (id: string) => void;
  /** Resolves to whether this account is out of the room. */
  readonly onRemove: (id: string) => Promise<boolean>;
}) {
  const { client, session, revision } = props;
  const [rooms, setRooms] = useState<RoomList>({ kind: "Loading" });
  /** How often the viewer asked for the list again. */
  const [asked, setAsked] = useState(0);
  const [isAsking, setIsAsking] = useState(false);
  useEffect(
    () =>
      watchRooms(client, session, (result) => {
        setIsAsking(false);
        setRooms((shown) =>
          Result.isSuccess(result)
            ? { kind: "Loaded", rooms: result.success }
            : // A refresh that fails keeps the list on screen; the next one tries again.
              shown.kind === "Loaded"
              ? shown
              : { kind: "Failed", problem: Problem.of(result.failure) },
        );
      }),
    [client, session, revision, asked],
  );
  return (
    <RoomsView
      client={client}
      servers={props.servers}
      rooms={rooms}
      isRefreshing={isAsking}
      onRefresh={() => {
        setIsAsking(true);
        setAsked((times) => times + 1);
      }}
      onOpen={props.onOpen}
      onRemove={props.onRemove}
    />
  );
}

/** The room a link leads to: one of this app's or multiplex.gg's, with or without `https://`. */
export function roomOfLink(text: string): string | undefined {
  const link = text.trim();
  const route = Route.parse(link) ?? Route.parse(`https://${link}`);
  return route?.kind === "Room" ? route.roomId : undefined;
}

function JoinWithLink(props: {
  readonly onOpen: (id: string) => void;
  readonly onClose: () => void;
}) {
  const [link, setLink] = useState("");
  const [isRefused, setIsRefused] = useState(false);
  const id = useId();
  function submit(event: FormEvent) {
    event.preventDefault();
    const room = roomOfLink(link);
    if (room === undefined) return setIsRefused(true);
    props.onClose();
    props.onOpen(room);
  }
  return (
    // The dialog lays out its header, panel and footer itself.
    <form onSubmit={submit} className="contents">
      <DialogHeader>
        <DialogTitle>Join with a link</DialogTitle>
        <DialogDescription id={id}>Paste the room link that the host sent you.</DialogDescription>
      </DialogHeader>
      <DialogPanel className="flex flex-col gap-2">
        <Input
          value={link}
          onChange={(event) => {
            setLink(event.target.value);
            setIsRefused(false);
          }}
          placeholder="https://multiplex.gg/room/"
          aria-label="Room link"
          aria-describedby={id}
          aria-invalid={isRefused}
          autoComplete="off"
          spellCheck={false}
          autoFocus
        />
        {isRefused ? (
          <ProblemText
            problem={Problem.say(
              "That is not a link to a Watch Together room. It has /room/ in it. Ask the host to copy it again.",
            )}
          />
        ) : null}
      </DialogPanel>
      <DialogFooter>
        <Button type="button" variant="outline" onClick={props.onClose}>
          Cancel
        </Button>
        <Button type="submit" disabled={link.trim() === ""}>
          Join
        </Button>
      </DialogFooter>
    </form>
  );
}

type RoomList =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly problem: Problem }
  | { readonly kind: "Loaded"; readonly rooms: readonly RoomData[] };

function RoomEntry(props: {
  readonly room: RoomData;
  readonly source: RoomSource;
  readonly onOpen: () => void;
  readonly onRemove: () => Promise<boolean>;
}) {
  const { room } = props;
  const found = useRoomTitle(props.source, room);
  const { title, subtitle } =
    found.kind === "Known"
      ? Facts.titles(found.item)
      : { title: room.title || "Watch Together", subtitle: undefined };
  const episode = found.kind === "Known" && found.item.type === "episode" ? subtitle : undefined;
  return (
    <li className="bg-card/70 flex items-center gap-4 rounded-xl border p-3 pr-4">
      <span className="bg-muted text-muted-foreground h-21 w-14 shrink-0 overflow-hidden rounded-md">
        <RoomPoster
          client={props.source.client}
          title={found}
          icon={<Film className="size-5" aria-hidden="true" />}
        />
      </span>
      <div className="flex min-w-0 flex-1 flex-col gap-1">
        {found.kind === "Loading" ? (
          <Skeleton className="my-1 h-4 w-40 max-w-full" />
        ) : (
          <span className="truncate font-medium">{title}</span>
        )}
        {episode === undefined ? null : <span className="truncate text-sm">{episode}</span>}
        <span
          className={cn(
            "text-muted-foreground text-sm",
            episode === undefined ? "line-clamp-2" : "truncate",
          )}
        >
          {namesOf(room)}
        </span>
      </div>
      <span className="hidden sm:block">
        <Faces people={room.users} className="ring-background size-7 ring-2" />
      </span>
      <div className="flex shrink-0 items-center gap-1">
        <Button type="button" variant="secondary" onClick={props.onOpen}>
          Join
        </Button>
        <RoomMenu title={title} place="Row" onJoin={props.onOpen} onRemove={props.onRemove} />
      </div>
    </li>
  );
}

const namesOf = (room: RoomData) =>
  room.users
    .map((user) => user.title)
    .filter((name) => name !== "")
    .join(", ");

export function RoomsView(props: {
  readonly client: WebClient;
  readonly servers: readonly VerifiedServer[];
  readonly rooms: RoomList;
  readonly isRefreshing: boolean;
  readonly onRefresh: () => void;
  readonly onOpen: (id: string) => void;
  /** Resolves to whether this account is out of the room. */
  readonly onRemove: (id: string) => Promise<boolean>;
}) {
  const { rooms } = props;
  const [isJoining, setIsJoining] = useState(false);
  return (
    <div className="flex w-full flex-1 flex-col gap-6 px-4 py-4 pb-24 md:px-8">
      <HiddenHeading>Watch Together</HiddenHeading>
      <div className="flex flex-wrap items-center justify-between gap-x-4 gap-y-3">
        <p className="text-muted-foreground text-sm">Rooms you host or are invited to on Plex.</p>
        <div className="flex items-center gap-2">
          <Button
            type="button"
            variant="outline"
            size="icon"
            aria-label="Refresh rooms"
            title="Refresh rooms"
            loading={props.isRefreshing}
            onClick={props.onRefresh}
          >
            <RotateCw />
          </Button>
          <Button type="button" variant="outline" onClick={() => setIsJoining(true)}>
            <Link2 />
            Join with a link
          </Button>
        </div>
      </div>
      <Dialog open={isJoining} onOpenChange={setIsJoining}>
        <DialogPopup className="max-w-md">
          {isJoining ? (
            <JoinWithLink onOpen={props.onOpen} onClose={() => setIsJoining(false)} />
          ) : null}
        </DialogPopup>
      </Dialog>
      {rooms.kind === "Failed" ? (
        <LoadFailed what="your rooms" problem={rooms.problem} />
      ) : rooms.kind === "Loading" ? (
        <ListSkelly name="multiplex-rooms" label="Loading Watch Together rooms" />
      ) : rooms.rooms.length === 0 ? (
        <div className="bg-card/60 flex flex-col items-center gap-3 rounded-2xl border p-10 text-center">
          <div className="bg-muted flex size-12 items-center justify-center rounded-full">
            <Users className="text-muted-foreground size-6" />
          </div>
          <p className="text-sm font-medium">No active rooms</p>
          <p className="text-muted-foreground max-w-sm text-xs">
            Nobody has invited you to a room yet. To start one, open a movie or an episode and press
            Watch Together.
          </p>
        </div>
      ) : (
        <ul className="flex flex-col gap-3">
          {rooms.rooms.map((room) => (
            <RoomEntry
              key={room.id}
              room={room}
              source={props}
              onOpen={() => props.onOpen(room.id)}
              onRemove={() => props.onRemove(room.id)}
            />
          ))}
        </ul>
      )}
    </div>
  );
}
