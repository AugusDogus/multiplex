/** The account's Watch Together rooms, on their own page and on Home. */
import { Result } from "effect";
import { Film, Link2, RotateCw, Users } from "lucide-react";
import { type FormEvent, memo, useEffect, useId, useState } from "react";
import type { Session } from "../client/auth";
import type { VerifiedServer } from "../client/discovery";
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
import { Home, type HomeProps } from "./Home";
import { itemPosterThumb } from "./itemPictures";
import { ListSkelly } from "./Loading";
import { HiddenHeading } from "./PageTitle";
import { Faces } from "./pictures";
import { Route } from "./router";
import { runResult } from "./run";
import { ServerImages, useServerImage } from "./serverImages";

/** Memoized, so a dialog or notice over Home does not redraw it. */
export const HomeWithRooms = memo(function HomeWithRooms({
  client,
  session,
  revision,
  ...props
}: Omit<HomeProps, "rooms"> & {
  readonly client: WebClient;
  readonly session: Session;
  /** Changes when the rooms should be read again. */
  readonly revision: number;
}) {
  const [rooms, setRooms] = useState<readonly RoomData[]>([]);
  useEffect(
    () =>
      watchRooms(client, session, (result) => {
        if (Result.isSuccess(result)) setRooms(result.success);
      }),
    [client, session, revision],
  );
  return (
    <>
      <HiddenHeading>Home</HiddenHeading>
      <Home {...props} rooms={rooms} />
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
    />
  );
}

/** The poster of what a room plays, from the server it plays on. */
function RoomPoster(props: {
  readonly client: WebClient;
  readonly servers: readonly VerifiedServer[];
  readonly room: RoomData;
}) {
  const { client, servers, room } = props;
  const source = room.sourceUri === undefined ? undefined : Together.parseSourceUri(room.sourceUri);
  const server = servers.find((s) => s.machineIdentifier === source?.machineIdentifier);
  return (
    <span className="bg-muted text-muted-foreground flex h-21 w-14 shrink-0 items-center justify-center overflow-hidden rounded-md">
      {source === undefined || server === undefined ? (
        <Film className="size-5" aria-hidden="true" />
      ) : (
        <ServerImages client={client} server={server}>
          <TitlePoster client={client} server={server} titleKey={source.key} />
        </ServerImages>
      )}
    </span>
  );
}

function TitlePoster(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly titleKey: string;
}) {
  const { client, server, titleKey } = props;
  const [thumb, setThumb] = useState<string>();
  useEffect(() => {
    let cancelled = false;
    // Without it the room is still there to open, under its name.
    void runResult(client.item(server, titleKey)).then((result) => {
      if (!cancelled && Result.isSuccess(result)) setThumb(itemPosterThumb(result.success));
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, titleKey]);
  const src = useServerImage(thumb, 160, 240);
  return src === undefined ? (
    <Film className="size-5" aria-hidden="true" />
  ) : (
    <img src={src} alt="" decoding="async" className="size-full object-cover" />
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
        <ListSkelly name="multiplex-rooms" count={3} label="Loading Watch Together rooms" />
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
            <li
              key={room.id}
              className="bg-card/70 flex items-center gap-4 rounded-xl border p-3 pr-4"
            >
              <RoomPoster client={props.client} servers={props.servers} room={room} />
              <div className="flex min-w-0 flex-1 flex-col gap-1">
                <span className="truncate font-medium">{room.title || "Watch Together"}</span>
                <span className="text-muted-foreground line-clamp-2 text-sm">{namesOf(room)}</span>
              </div>
              <span className="hidden sm:block">
                <Faces people={room.users} className="ring-background size-7 ring-2" />
              </span>
              <Button type="button" variant="secondary" onClick={() => props.onOpen(room.id)}>
                Join
              </Button>
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}
