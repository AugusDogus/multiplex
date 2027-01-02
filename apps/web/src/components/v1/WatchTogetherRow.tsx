import { Play, Users } from "lucide-react";
import { shelfPosterWidth } from "~/app/gridClass";
import { InAppLink } from "~/app/inAppLink";
import { Faces } from "~/app/pictures";
import { Route } from "~/app/router";
import { RoomPoster, type RoomSource, useRoomTitle } from "~/app/roomTitle";
import { Facts } from "~/client/facts";
import type { MediaItem } from "~/client/library";
import type { Room } from "~/client/together";
import { Skeleton } from "~/components/ui/skeleton";
import { cn } from "~/lib/utils";
import { MediaCarousel } from "./MediaCarousel";
import { RoomMenu } from "./RoomMenu";

export interface WatchTogetherRowProps {
  readonly rooms: readonly Room[];
  readonly source: RoomSource;
  /** What a room plays, if Home has it already. */
  readonly knownTitle: (room: Room) => MediaItem | undefined;
  readonly onOpenRoom: (roomId: string) => void;
  /** Resolves to whether this account is out of the room. */
  readonly onRemoveRoom: (roomId: string) => Promise<boolean>;
}

export function WatchTogetherRow(props: WatchTogetherRowProps) {
  const { rooms, source, knownTitle, onOpenRoom, onRemoveRoom } = props;
  if (rooms.length === 0) return null;

  return (
    <MediaCarousel
      header={<h2 className="text-xl font-semibold tracking-tight sm:text-2xl">Watch Together</h2>}
    >
      {rooms.map((room) => (
        <WatchTogetherRoomCard
          key={room.id}
          room={room}
          source={source}
          known={knownTitle(room)}
          onOpen={() => onOpenRoom(room.id)}
          onRemove={() => onRemoveRoom(room.id)}
        />
      ))}
    </MediaCarousel>
  );
}

function WatchTogetherRoomCard({
  room,
  source,
  known,
  onOpen,
  onRemove,
}: {
  readonly room: Room;
  readonly source: RoomSource;
  readonly known: MediaItem | undefined;
  readonly onOpen: () => void;
  readonly onRemove: () => Promise<boolean>;
}) {
  const found = useRoomTitle(source, room, known);
  const href = Route.format({ kind: "Room", roomId: room.id });
  const title =
    found.kind === "Known" ? Facts.titles(found.item).title : room.title || "Watch Together";

  return (
    <div className={cn("group relative flex shrink-0 flex-col gap-2", shelfPosterWidth)}>
      <a
        href={href}
        aria-label={`Open Watch Together room for ${title}`}
        onClick={(event) => InAppLink.follow(event, onOpen)}
        className="focus-visible:ring-ring flex flex-col gap-2 rounded-md focus-visible:ring-2 focus-visible:outline-none"
      >
        <div className="bg-muted relative aspect-2/3 w-full overflow-hidden rounded-md shadow-lg transition-[transform,box-shadow] duration-200 ease-out group-hover:shadow-xl">
          <RoomPoster
            client={source.client}
            title={found}
            icon={<Play className="text-muted-foreground size-10" aria-hidden="true" />}
          />

          <span className="absolute top-2 left-2 flex items-center gap-1 rounded-full bg-black/55 px-2 py-1 text-[11px] font-medium text-white backdrop-blur-sm">
            <Users className="size-3" />
            Together
          </span>

          <div className="pointer-events-none absolute inset-0 hidden items-center justify-center bg-black/40 opacity-0 transition-opacity duration-200 ease-out group-hover:opacity-100 md:flex">
            <span className="flex size-11 items-center justify-center rounded-full bg-white/95 text-black shadow-lg">
              <Play className="size-5 translate-x-px fill-current" />
            </span>
          </div>

          {room.users.length > 0 ? (
            <div className="absolute inset-x-0 bottom-0 flex items-end p-2">
              <div className="pointer-events-none absolute inset-x-0 bottom-0 h-16 bg-linear-to-t from-black/70 to-transparent" />
              <span className="relative">
                <Faces people={room.users} className="ring-background size-6 ring-2" />
              </span>
            </div>
          ) : null}
        </div>

        <div className="min-w-0">
          {found.kind === "Loading" ? (
            <Skeleton className="my-0.5 h-3.5 w-3/4" />
          ) : (
            <h3 className="truncate text-sm leading-tight font-medium">{title}</h3>
          )}
          <p className="text-muted-foreground truncate text-xs leading-tight">
            {formatParticipants(room.users)}
          </p>
        </div>
      </a>
      <RoomMenu title={title} place="Poster" onJoin={onOpen} onRemove={onRemove} />
    </div>
  );
}

function formatParticipants(users: Room["users"]): string {
  const names = users.map((user) => user.title).filter((name) => name.length > 0);
  if (names.length === 0) return "Watch Together session";
  if (names.length === 1) return names[0] ?? "Watch Together session";
  if (names.length === 2) return `${names[0]} and ${names[1]}`;
  return `${names[0]} and ${names.length - 1} others`;
}
