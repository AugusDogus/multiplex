import { Play, Users } from "lucide-react";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import { useServerImage } from "~/app/serverImages";
import type { Room } from "~/client/together";
import { Avatar, AvatarFallback } from "~/components/ui/avatar";
import { MediaCarousel } from "./MediaCarousel";

export interface WatchTogetherRowProps {
  readonly rooms: readonly Room[];
  readonly thumbOf: (room: Room) => string | undefined;
  readonly onOpenRoom: (roomId: string) => void;
}

export function WatchTogetherRow({ rooms, thumbOf, onOpenRoom }: WatchTogetherRowProps) {
  if (rooms.length === 0) return null;

  return (
    <MediaCarousel
      header={<h2 className="text-2xl font-semibold tracking-tight">Watch Together</h2>}
    >
      {rooms.map((room) => (
        <WatchTogetherRoomCard
          key={room.id}
          room={room}
          thumb={thumbOf(room)}
          onOpen={() => onOpenRoom(room.id)}
        />
      ))}
    </MediaCarousel>
  );
}

function WatchTogetherRoomCard({
  room,
  thumb,
  onOpen,
}: {
  readonly room: Room;
  readonly thumb: string | undefined;
  readonly onOpen: () => void;
}) {
  const posterUrl = useServerImage(thumb);
  const href = Route.format({ kind: "Room", roomId: room.id });
  const title = room.title || "Watch Together";

  return (
    <div className="group relative flex w-[160px] shrink-0 flex-col gap-2">
      <a
        href={href}
        aria-label={`Open Watch Together room for ${title}`}
        onClick={(event) => InAppLink.follow(event, onOpen)}
        className="focus-visible:ring-ring flex flex-col gap-2 rounded-md focus-visible:ring-2 focus-visible:outline-none"
      >
        <div className="bg-muted relative h-[240px] w-[160px] overflow-hidden rounded-md shadow-lg transition-[transform,box-shadow] duration-200 ease-out group-hover:shadow-xl">
          {posterUrl ? (
            <img
              src={posterUrl}
              alt={`${title} poster`}
              className="size-full rounded-[inherit] object-cover"
              decoding="async"
            />
          ) : (
            <div className="flex size-full items-center justify-center">
              <Play className="text-muted-foreground size-10" />
            </div>
          )}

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
              <div className="relative flex -space-x-2">
                {room.users.slice(0, 4).map((user) => (
                  <Avatar key={user.id} className="ring-background size-6 ring-2">
                    <AvatarFallback className="text-[10px]">
                      {user.title.slice(0, 1).toUpperCase()}
                    </AvatarFallback>
                  </Avatar>
                ))}
              </div>
            </div>
          ) : null}
        </div>

        <div className="min-w-0">
          <h3 className="truncate text-sm leading-tight font-medium">{title}</h3>
          <p className="text-muted-foreground truncate text-xs leading-tight">
            {formatParticipants(room.users)}
          </p>
        </div>
      </a>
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
