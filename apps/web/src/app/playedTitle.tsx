/** How a title that was played and whoever played it look in a list. */
import { Film, Music } from "lucide-react";
import type { ReactNode } from "react";
import type { Session } from "../client/auth";
import { ownerId, type PlayedTitle, type Viewer } from "../client/activity";
import { Avatar, AvatarFallback, AvatarImage } from "../components/ui/avatar";
import { Account } from "../components/v1/account";
import { cn } from "../lib/utils";
import { InAppLink } from "./inAppLink";
import { useNearViewport } from "./nearViewport";
import { usePictures } from "./pictures";
import { Picture, useServerHref, useServerPicture } from "./serverImages";

/** The name of everybody who was ever on the server. */
export type NameOf = (viewer: number) => string;

/** The owner goes by the name of the account, which is the one that looks. */
export const namesOf =
  (viewers: readonly Viewer[], user: Session["user"]): NameOf =>
  (viewer) =>
    viewer === ownerId ? user.title : (viewers.find(({ id }) => id === viewer)?.name ?? "Somebody");

export function ViewerFace(props: {
  readonly viewer: Viewer;
  readonly user: Session["user"];
  readonly className: string;
}) {
  const { viewer, user } = props;
  // The server has a number of its own for its owner. The others have the one of their account.
  const picture = usePictures(true)(viewer.id === ownerId ? user.id : viewer.id);
  return (
    <Avatar className={props.className} aria-hidden="true">
      {picture === undefined ? null : <AvatarImage src={picture} alt="" />}
      <AvatarFallback className="text-[10px]">
        {Account.initials(viewer.name).slice(0, 1)}
      </AvatarFallback>
    </Avatar>
  );
}

/** Its picture and its name, all of which opens its page, beside what there is to say of it. */
export function PlayedRow(props: {
  readonly title: PlayedTitle;
  readonly number?: number;
  readonly onOpenKey: (ratingKey: string) => void;
  readonly className?: string;
  readonly pictureClass?: string;
  /** Lies over the picture. */
  readonly over?: ReactNode;
  readonly children: ReactNode;
}) {
  const { title, number, onOpenKey } = props;
  const { ratingKey, name, line } = title;
  const [row, near] = useNearViewport<HTMLDivElement>();
  const hrefOf = useServerHref();
  const isSquare = title.type === "track";
  const picture = useServerPicture(title.picture, 192, isSquare ? 192 : 288, near);
  const Icon = isSquare ? Music : Film;
  return (
    <div
      ref={row}
      className={cn(
        "relative flex items-center gap-3 rounded-lg py-1.5 transition-colors",
        ratingKey !== undefined && "hover:bg-accent/60",
        props.className,
      )}
    >
      {number === undefined ? null : (
        <span className="text-muted-foreground w-6 shrink-0 text-center text-sm tabular-nums">
          {number}
        </span>
      )}
      <div
        className={cn(
          "bg-muted relative w-10 shrink-0 overflow-hidden rounded sm:w-12",
          isSquare ? "aspect-square" : "aspect-2/3",
          props.pictureClass,
        )}
      >
        <Picture
          of={picture}
          alt=""
          icon={<Icon className="text-muted-foreground size-4 opacity-40" aria-hidden="true" />}
        />
        {props.over}
      </div>
      <div className="flex min-w-0 flex-1 flex-col gap-0.5">
        {ratingKey === undefined ? (
          <span className="truncate text-sm font-medium">{name}</span>
        ) : (
          <a
            href={hrefOf({ kind: "Item", ratingKey })}
            onClick={(event) => InAppLink.follow(event, () => onOpenKey(ratingKey))}
            className="focus-visible:after:ring-ring truncate text-sm font-medium outline-none after:absolute after:inset-0 after:rounded-lg focus-visible:after:ring-2"
          >
            {name}
          </a>
        )}
        {line === undefined ? null : (
          <span className="text-muted-foreground truncate text-xs">{line}</span>
        )}
        {props.children}
      </div>
    </div>
  );
}
