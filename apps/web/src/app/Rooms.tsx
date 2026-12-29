/** The account's Watch Together rooms, on their own page and on Home. */
import { Result } from "effect";
import { Play, Users } from "lucide-react";
import { memo, useEffect, useState } from "react";
import type { Session } from "../client/auth";
import type { WebClient } from "../client/index";
import { type Described, Problem } from "../client/problem";
import type { Room as RoomData } from "../client/together";
import { Badge } from "../components/ui/badge";
import { Button } from "../components/ui/button";
import { LoadFailed } from "../components/ui/problem";
import { Home, type HomeProps } from "./Home";
import { ListSkelly } from "./Loading";
import { HiddenHeading } from "./PageTitle";
import { runResult } from "./run";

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

const members = (count: number) => (count === 1 ? "1 member" : `${count} members`);

export function Rooms(props: {
  readonly client: WebClient;
  readonly session: Session;
  /** Changes when the rooms should be read again. */
  readonly revision: number;
  readonly onOpen: (id: string) => void;
}) {
  const { client, session, revision } = props;
  const [rooms, setRooms] = useState<RoomList>({ kind: "Loading" });
  useEffect(
    () =>
      watchRooms(client, session, (result) =>
        setRooms((shown) =>
          Result.isSuccess(result)
            ? { kind: "Loaded", rooms: result.success }
            : // A refresh that fails keeps the list on screen; the next one tries again.
              shown.kind === "Loaded"
              ? shown
              : { kind: "Failed", problem: Problem.of(result.failure) },
        ),
      ),
    [client, session, revision],
  );
  return <RoomsView rooms={rooms} onOpen={props.onOpen} />;
}

type RoomList =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly problem: Problem }
  | { readonly kind: "Loaded"; readonly rooms: readonly RoomData[] };

export function RoomsView(props: {
  readonly rooms: RoomList;
  readonly onOpen: (id: string) => void;
}) {
  const { rooms } = props;
  return (
    <div className="flex w-full flex-1 flex-col gap-6 px-4 py-4 pb-24 md:px-8">
      <header className="flex flex-col gap-1">
        <h1 className="text-2xl font-semibold tracking-tight">Watch Together</h1>
        <p className="text-muted-foreground text-sm">Rooms you host or are invited to on Plex.</p>
      </header>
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
              className="bg-card/70 flex items-center justify-between gap-4 rounded-xl border p-4"
            >
              <div className="flex min-w-0 flex-col gap-1">
                <span className="truncate font-medium">{room.title}</span>
                <div className="flex items-center gap-2">
                  <Badge variant="secondary">{members(room.users.length)}</Badge>
                </div>
              </div>
              <Button type="button" variant="secondary" onClick={() => props.onOpen(room.id)}>
                <Play className="size-3.5 fill-current" />
                Open
              </Button>
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}
