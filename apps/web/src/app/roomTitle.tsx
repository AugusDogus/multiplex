/** What a Watch Together room plays. The room itself names only its address on a server. */
import { Effect } from "effect";
import type { ReactNode } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { type Room, Together } from "../client/together";
import { itemPosterThumb, posterSize } from "./itemPictures";
import { useKept } from "./kept";
import { OnServer, Picture, useServerPicture } from "./serverImages";
import { usePageCache } from "./warm";

export type RoomTitle =
  | { readonly kind: "Loading" }
  | { readonly kind: "Known"; readonly item: MediaItem; readonly server: VerifiedServer }
  /** Its server is not here, or does not have it any more. The room still opens. */
  | { readonly kind: "Unknown" };

export type RoomSource = {
  readonly client: WebClient;
  /** The servers a room may play from. */
  readonly servers: readonly VerifiedServer[];
};

/** Reads what `room` plays from the server it plays on, unless that is `known` already. */
export function useRoomTitle(
  { client, servers }: RoomSource,
  room: Room,
  known?: MediaItem,
): RoomTitle {
  const cache = usePageCache();
  const source = room.sourceUri === undefined ? undefined : Together.parseSourceUri(room.sourceUri);
  const server = servers.find((s) => s.machineIdentifier === source?.machineIdentifier);
  const isAsked = source !== undefined && server !== undefined && known === undefined;
  const { state } = useKept(cache.roomTitles, isAsked ? room.sourceUri : undefined, () =>
    source === undefined || server === undefined
      ? Effect.fail({ message: `The server of room ${room.id} is not connected.` })
      : client.item(server, source.key),
  );
  if (server === undefined) return { kind: "Unknown" };
  if (known !== undefined) return { kind: "Known", item: known, server };
  switch (state.kind) {
    case "Loading":
      return isAsked ? { kind: "Loading" } : { kind: "Unknown" };
    case "Loaded":
      return { kind: "Known", item: state.value, server };
    case "Failed":
      return { kind: "Unknown" };
  }
}

/** Fills the box it is in: empty until the poster is there, an icon when there is none. */
export function RoomPoster(props: {
  readonly client: WebClient;
  readonly title: RoomTitle;
  readonly icon: ReactNode;
}) {
  const { client, title, icon } = props;
  switch (title.kind) {
    case "Loading":
      return null;
    case "Unknown":
      return <div className="flex size-full items-center justify-center">{icon}</div>;
    case "Known":
      return (
        <OnServer client={client} server={title.server}>
          <ItemPoster item={title.item} icon={icon} />
        </OnServer>
      );
  }
}

function ItemPoster(props: { readonly item: MediaItem; readonly icon: ReactNode }) {
  const picture = useServerPicture(
    itemPosterThumb(props.item),
    posterSize.width,
    posterSize.height,
  );
  // The title beside it says the same.
  return <Picture of={picture} alt="" icon={props.icon} />;
}
