import {
  Bookmark,
  BookmarkCheck,
  Check,
  EyeOff,
  FileText,
  Film,
  ImageIcon,
  Info,
  ListEnd,
  ListPlus,
  ListStart,
  type LucideIcon,
  MoreHorizontal,
  Music,
  Play,
  Radio,
  Trash2,
  Users,
} from "lucide-react";
import { memo, type MouseEvent, useState } from "react";
import { InAppLink } from "~/app/inAppLink";
import { posterSize } from "~/app/itemPictures";
import { useNearViewport } from "~/app/nearViewport";
import { useServerPicture } from "~/app/serverImages";
import { useRest } from "~/app/useRest";
import type { QueueEnd } from "~/client/playQueue";
import { Button } from "~/components/ui/button";
import { Menu, MenuItem, MenuPopup, MenuSeparator, MenuTrigger } from "~/components/ui/menu";
import { cn } from "~/lib/utils";
import { MediaProgressBar } from "./MediaProgressBar";

export type PosterCardShape = "poster" | "square" | "photo" | "channel";

export interface MediaPosterCardProps {
  readonly title: string;
  readonly subtitle?: string | undefined;
  readonly thumb?: string | undefined;
  readonly shape?: PosterCardShape;
  readonly href?: string | undefined;
  readonly progress?: number | undefined;
  readonly watched?: boolean | undefined;
  readonly priority?: boolean;
  readonly skeleton?: boolean;
  /** Lines to leave room for under the title, where every card has to be as tall. */
  readonly lines?: number | undefined;
  readonly onOpen: () => void;
  /** A mouse rests on it, or the keyboard stays on it: it may be opened next. */
  readonly onRest?: (() => void) | undefined;
  readonly onNavigateClick?: ((event: MouseEvent) => void) | undefined;
  readonly onPlay?: (() => void) | undefined;
  readonly onWatchTogether?: (() => void) | undefined;
  readonly onMarkWatched?: (() => void) | undefined;
  readonly onMarkUnwatched?: (() => void) | undefined;
  readonly onToggleWatchlist?: (() => void) | undefined;
  readonly onWatchlist?: boolean | undefined;
  readonly onAddToPlaylist?: (() => void) | undefined;
  readonly onGetInfo?: (() => void) | undefined;
  /** Adds it to the music that plays. */
  readonly onQueue?: ((end: QueueEnd) => void) | undefined;
  readonly onRemoveFromContinueWatching?: (() => void) | undefined;
}

/** Artwork fills the tile's width, so a grid can size the tile to its column. */
const ART_CLASSES: Record<PosterCardShape, string> = {
  poster: "aspect-[160/240]",
  square: "aspect-square",
  photo: "aspect-[4/3]",
  channel: "aspect-[240/136]",
};

const WIDTH_CLASSES: Record<PosterCardShape, string> = {
  poster: "w-[160px]",
  square: "w-[160px]",
  photo: "w-[240px]",
  channel: "w-[240px]",
};

const PLACEHOLDER_ICONS: Record<PosterCardShape, LucideIcon> = {
  poster: Film,
  square: Music,
  photo: ImageIcon,
  channel: Radio,
};

const BlankLines = ({ count }: { readonly count: number }) =>
  Array.from({ length: Math.max(0, count) }, (_, index) => (
    <div key={index} aria-hidden="true">
      {"\u00a0"}
    </div>
  ));

/**
 * The place of a card in a list, as large as the card would be: a plain box while the title is on
 * its way, or the name of something that Multiplex cannot show. Memoized, as a list can have many.
 */
export const PosterPlace = memo(function PosterPlace(props: {
  readonly shape: PosterCardShape;
  readonly lines: number;
  /** What a screen reader says of it. */
  readonly label: string;
  /** Set for what cannot be shown. */
  readonly title?: string | undefined;
}) {
  const { shape, lines, title } = props;
  const isComing = title === undefined;
  const Icon = PLACEHOLDER_ICONS[shape];
  return (
    <div
      // The keyboard can stop here, or it would leave a list that is still coming in.
      tabIndex={0}
      role="group"
      aria-label={props.label}
      aria-busy={isComing || undefined}
      className={cn(
        "mpx-tile focus-visible:ring-ring relative flex shrink-0 flex-col gap-2 rounded-md outline-none focus-visible:ring-2",
        WIDTH_CLASSES[shape],
      )}
    >
      <div
        className={cn(
          "bg-muted flex min-h-0 w-full items-center justify-center rounded-md shadow-lg",
          ART_CLASSES[shape],
        )}
      >
        {isComing ? null : (
          <Icon className="text-muted-foreground size-8 opacity-40" aria-hidden="true" />
        )}
      </div>
      <div className="flex w-full flex-col gap-1">
        <div className="truncate text-sm leading-tight font-medium">{title ?? "\u00a0"}</div>
        {lines > 0 ? (
          <div className="text-muted-foreground text-xs leading-tight">
            {isComing ? null : <div className="truncate">Cannot be shown</div>}
            <BlankLines count={isComing ? lines : lines - 1} />
          </div>
        ) : null}
      </div>
    </div>
  );
});

export function MediaPosterCard({
  title,
  subtitle,
  thumb,
  shape = "poster",
  href,
  progress,
  watched = false,
  priority = false,
  skeleton = false,
  lines = 0,
  onOpen,
  onRest,
  onNavigateClick,
  onPlay,
  onWatchTogether,
  onMarkWatched,
  onMarkUnwatched,
  onToggleWatchlist,
  onWatchlist,
  onAddToPlaylist,
  onGetInfo,
  onQueue,
  onRemoveFromContinueWatching,
}: MediaPosterCardProps) {
  // Off-screen cards keep their title and link but load no artwork and mount no menu.
  const [tile, near] = useNearViewport<HTMLDivElement>();
  const picture = useServerPicture(thumb, posterSize.width, posterSize.height, near);
  const rest = useRest(onRest);
  const [failedSrc, setFailedSrc] = useState<string | undefined>(undefined);
  const [menuOpen, setMenuOpen] = useState(false);
  const artworkSrc =
    picture.kind === "Shown" && picture.url !== failedSrc ? picture.url : undefined;
  const PlaceholderIcon = PLACEHOLDER_ICONS[shape];

  const progressPercent =
    progress !== undefined && progress > 0 ? Math.min(progress * 100, 100) : 0;
  const showWatched = watched && progressPercent === 0;
  const hasMenu =
    near &&
    Boolean(
      onWatchTogether ||
      onRemoveFromContinueWatching ||
      onPlay ||
      onMarkWatched ||
      onMarkUnwatched ||
      onToggleWatchlist ||
      onAddToPlaylist ||
      onGetInfo ||
      onQueue,
    );

  const openAriaLabel = subtitle ? `${title}, ${subtitle}` : `View details for ${title}`;

  function handleLinkClick(event: MouseEvent) {
    if (onNavigateClick) {
      onNavigateClick(event);
      if (event.defaultPrevented) return;
    }
    InAppLink.follow(event, onOpen);
  }

  function handleButtonClick(event: MouseEvent) {
    if (onNavigateClick) {
      onNavigateClick(event);
      if (event.defaultPrevented) return;
    }
    onOpen();
  }

  const artContent = (
    <>
      {skeleton ? (
        <img
          src="data:image/svg+xml,%3Csvg xmlns=%27http://www.w3.org/2000/svg%27 viewBox=%270 0 2 3%27/%3E"
          alt=""
          className="h-full w-full rounded-[inherit] object-cover"
        />
      ) : artworkSrc ? (
        <img
          src={artworkSrc}
          alt={title}
          loading={priority ? "eager" : "lazy"}
          decoding="async"
          className="h-full w-full rounded-[inherit] object-cover"
          onError={() => setFailedSrc(artworkSrc)}
        />
      ) : picture.kind === "Loading" ? null : (
        <div className="flex h-full w-full items-center justify-center rounded-[inherit]">
          <PlaceholderIcon className="text-muted-foreground size-8 opacity-40" aria-hidden="true" />
        </div>
      )}

      {progressPercent > 0 ? (
        <>
          {artworkSrc ? (
            <div className="pointer-events-none absolute inset-x-0 bottom-0 h-12 bg-linear-to-t from-black/60 to-transparent" />
          ) : null}
          <MediaProgressBar
            value={progressPercent}
            className={cn(
              "absolute inset-x-2 bottom-2 h-1 overflow-hidden rounded-full",
              artworkSrc ? "bg-white/30" : "bg-foreground/15",
            )}
            fillClassName={cn(
              "transition-all duration-300",
              artworkSrc ? "bg-white" : "bg-primary",
            )}
          />
        </>
      ) : null}

      {showWatched ? (
        <div
          className="absolute right-2 bottom-2 flex size-5 items-center justify-center rounded-full bg-black/65 text-white backdrop-blur-sm"
          aria-hidden="true"
        >
          <Check className="size-3" />
        </div>
      ) : null}

      {artworkSrc && !skeleton ? (
        <div className="ring-foreground/10 pointer-events-none absolute inset-0 rounded-[inherit] ring-1 ring-inset" />
      ) : null}
    </>
  );

  const under = subtitle?.split("\n") ?? [];
  const metadataContent = (
    <>
      <h3
        className={cn("truncate text-sm leading-tight font-medium", skeleton && "w-fit max-w-full")}
      >
        {title}
      </h3>
      {subtitle || lines > 0 ? (
        <div
          className={cn(
            "text-muted-foreground text-xs leading-tight",
            skeleton && "w-fit max-w-full",
          )}
        >
          {under.map((line) => (
            <div key={line} className="truncate">
              {line}
            </div>
          ))}
          <BlankLines count={lines - under.length} />
        </div>
      ) : null}
      {showWatched ? <span className="sr-only">Watched</span> : null}
    </>
  );

  return (
    <div
      ref={tile}
      {...rest}
      className={cn("mpx-tile relative flex shrink-0 flex-col gap-2", WIDTH_CLASSES[shape])}
      data-shape={shape}
    >
      {/* Without `min-h-0` a picture of another shape stretches the tile to its own. */}
      <div className={cn("group relative min-h-0 w-full", ART_CLASSES[shape])}>
        {href ? (
          <a
            href={href}
            aria-label={openAriaLabel}
            onClick={handleLinkClick}
            className="bg-muted relative block size-full overflow-hidden rounded-md shadow-lg transition-[transform,box-shadow] duration-200 ease-out group-hover:shadow-xl active:scale-[0.98] md:active:scale-100"
          >
            {artContent}
          </a>
        ) : (
          <button
            type="button"
            aria-label={openAriaLabel}
            onClick={handleButtonClick}
            className="bg-muted relative block size-full cursor-pointer overflow-hidden rounded-md text-left shadow-lg transition-[transform,box-shadow] duration-200 ease-out group-hover:shadow-xl active:scale-[0.98] md:active:scale-100"
          >
            {artContent}
          </button>
        )}

        {hasMenu ? (
          <div
            className={cn(
              "absolute top-1.5 right-1.5 z-20 flex md:top-2 md:right-2 items-center gap-1 transition-opacity duration-150 ease-out",
              menuOpen
                ? "opacity-100"
                : "md:pointer-fine:pointer-events-none md:pointer-fine:opacity-0 md:pointer-fine:group-focus-within:pointer-events-auto md:pointer-fine:group-focus-within:opacity-100 md:pointer-fine:group-hover:pointer-events-auto md:pointer-fine:group-hover:opacity-100",
            )}
          >
            {onWatchTogether ? (
              <Button
                type="button"
                variant="glass"
                size="icon-sm"
                aria-label={`Watch Together ${title}`}
                onClick={onWatchTogether}
                className="hidden rounded-full shadow-lg transition-transform duration-150 ease-out active:scale-[0.97] md:inline-flex"
              >
                <Users className="size-3.5" />
              </Button>
            ) : null}
            <Menu open={menuOpen} onOpenChange={setMenuOpen}>
              <MenuTrigger
                render={
                  <Button
                    type="button"
                    variant="glass"
                    size="icon-sm"
                    aria-label={`Options for ${title}`}
                    className="rounded-full shadow-lg transition-transform duration-150 ease-out active:scale-[0.97] max-md:size-7 max-md:after:absolute max-md:after:-inset-2"
                  />
                }
              >
                <MoreHorizontal />
              </MenuTrigger>
              <MenuPopup align="end">
                {onPlay ? (
                  <MenuItem onClick={onPlay}>
                    <Play />
                    Play
                  </MenuItem>
                ) : null}
                {onWatchTogether ? (
                  <MenuItem onClick={onWatchTogether}>
                    <Users />
                    Watch Together
                  </MenuItem>
                ) : null}
                {onQueue ? (
                  <>
                    <MenuItem onClick={() => onQueue("Next")}>
                      <ListStart />
                      Play Next
                    </MenuItem>
                    <MenuItem onClick={() => onQueue("Last")}>
                      <ListEnd />
                      Add to Queue
                    </MenuItem>
                  </>
                ) : null}
                {onMarkWatched ? (
                  <MenuItem onClick={onMarkWatched}>
                    <Check />
                    Mark Watched
                  </MenuItem>
                ) : null}
                {onMarkUnwatched ? (
                  <MenuItem onClick={onMarkUnwatched}>
                    <EyeOff />
                    Mark Unwatched
                  </MenuItem>
                ) : null}
                {onToggleWatchlist ? (
                  <MenuItem onClick={onToggleWatchlist}>
                    {onWatchlist ? <BookmarkCheck /> : <Bookmark />}
                    {onWatchlist ? "Remove from Watchlist" : "Add to Watchlist"}
                  </MenuItem>
                ) : null}
                {onAddToPlaylist ? (
                  <MenuItem onClick={onAddToPlaylist}>
                    <ListPlus />
                    Add to Playlist
                  </MenuItem>
                ) : null}
                <MenuSeparator />
                <MenuItem onClick={onOpen}>
                  <Info />
                  Details
                </MenuItem>
                {onGetInfo ? (
                  <MenuItem onClick={onGetInfo}>
                    <FileText />
                    Get Info
                  </MenuItem>
                ) : null}
                {onRemoveFromContinueWatching ? (
                  <>
                    <MenuSeparator />
                    <MenuItem variant="destructive" onClick={onRemoveFromContinueWatching}>
                      <Trash2 />
                      Remove from Continue Watching
                    </MenuItem>
                  </>
                ) : null}
              </MenuPopup>
            </Menu>
          </div>
        ) : null}

        {near && onPlay ? (
          <div className="pointer-events-none absolute inset-0 hidden items-center justify-center rounded-md bg-black/60 opacity-0 transition-opacity duration-200 group-hover:opacity-100 md:flex">
            <Button
              type="button"
              variant="secondary"
              size="icon"
              className="pointer-events-auto size-12 rounded-full"
              onClick={onPlay}
              aria-label={`Play ${title}`}
            >
              <Play className="ml-0.5 fill-current" />
            </Button>
          </div>
        ) : null}
      </div>

      {href ? (
        <a
          href={href}
          onClick={handleLinkClick}
          className="focus-visible:ring-ring flex w-full flex-col gap-1 rounded-sm text-left focus-visible:ring-2 focus-visible:outline-none"
        >
          {metadataContent}
        </a>
      ) : (
        <button
          type="button"
          onClick={handleButtonClick}
          className="focus-visible:ring-ring flex w-full cursor-pointer flex-col gap-1 rounded-sm text-left focus-visible:ring-2 focus-visible:outline-none"
        >
          {metadataContent}
        </button>
      )}
    </div>
  );
}
