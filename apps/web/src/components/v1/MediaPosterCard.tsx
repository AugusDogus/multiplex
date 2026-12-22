import {
  Bookmark,
  BookmarkCheck,
  Check,
  CirclePlay,
  EyeOff,
  FileText,
  Info,
  ListPlus,
  MoreHorizontal,
  Play,
  Radio,
  Trash2,
  Users,
} from "lucide-react";
import { type MouseEvent, useState } from "react";
import { InAppLink } from "~/app/inAppLink";
import { useServerImage } from "~/app/serverImages";
import { Button } from "~/components/ui/button";
import { Menu, MenuItem, MenuPopup, MenuSeparator, MenuTrigger } from "~/components/ui/menu";
import { cn } from "~/lib/utils";
import { MediaProgressBar } from "./MediaProgressBar";

export type PosterCardShape = "poster" | "square" | "still" | "channel";

export interface MediaPosterCardProps {
  readonly title: string;
  readonly subtitle?: string | undefined;
  readonly thumb?: string | undefined;
  readonly shape?: PosterCardShape;
  readonly href?: string | undefined;
  readonly progress?: number | undefined;
  readonly badge?: string | undefined;
  readonly live?: boolean;
  readonly priority?: boolean;
  readonly skeleton?: boolean;
  readonly className?: string;
  readonly onOpen: () => void;
  readonly onNavigateClick?: ((event: MouseEvent) => void) | undefined;
  readonly onPlay?: (() => void) | undefined;
  readonly onWatchTogether?: (() => void) | undefined;
  readonly onMarkWatched?: (() => void) | undefined;
  readonly onMarkUnwatched?: (() => void) | undefined;
  readonly onToggleWatchlist?: (() => void) | undefined;
  readonly onWatchlist?: boolean | undefined;
  readonly onAddToPlaylist?: (() => void) | undefined;
  readonly onGetInfo?: (() => void) | undefined;
  readonly onRemoveFromContinueWatching?: (() => void) | undefined;
}

const SIZE_CLASSES: Record<PosterCardShape, string> = {
  poster: "h-[240px] w-[160px]",
  square: "h-[160px] w-[160px]",
  still: "h-[146px] w-[260px]",
  channel: "h-[136px] w-[240px]",
};

const LABEL_WIDTH_CLASSES: Record<PosterCardShape, string> = {
  poster: "w-[160px]",
  square: "w-[160px]",
  still: "w-[260px]",
  channel: "w-[240px]",
};

export function MediaPosterCard({
  title,
  subtitle,
  thumb,
  shape = "poster",
  href,
  progress,
  badge,
  live = false,
  priority = false,
  skeleton = false,
  className,
  onOpen,
  onNavigateClick,
  onPlay,
  onWatchTogether,
  onMarkWatched,
  onMarkUnwatched,
  onToggleWatchlist,
  onWatchlist,
  onAddToPlaylist,
  onGetInfo,
  onRemoveFromContinueWatching,
}: MediaPosterCardProps) {
  const imageSrc = useServerImage(thumb);
  const [imageFailed, setImageFailed] = useState(false);
  const [menuOpen, setMenuOpen] = useState(false);

  const progressPercent =
    progress !== undefined && progress > 0 ? Math.min(progress * 100, 100) : 0;
  const hasMenu = Boolean(
    onWatchTogether ||
    onRemoveFromContinueWatching ||
    onPlay ||
    onMarkWatched ||
    onMarkUnwatched ||
    onToggleWatchlist ||
    onAddToPlaylist ||
    onGetInfo,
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
      ) : imageSrc && !imageFailed ? (
        <img
          src={imageSrc}
          alt={title}
          loading={priority ? "eager" : "lazy"}
          decoding="async"
          className="h-full w-full rounded-[inherit] object-cover"
          onError={() => setImageFailed(true)}
        />
      ) : (
        <div className="flex h-full w-full items-center justify-center rounded-[inherit]">
          {shape === "channel" ? (
            <Radio className="text-muted-foreground size-10" />
          ) : (
            <CirclePlay className="text-muted-foreground size-12" />
          )}
        </div>
      )}

      {badge ? (
        <div className="absolute top-2 left-2 flex items-center gap-1.5 rounded-full bg-black/65 px-2 py-0.5 text-[11px] font-medium text-white backdrop-blur-sm">
          {live ? <span className="size-1.5 rounded-full bg-red-500" aria-hidden="true" /> : null}
          <span>{badge}</span>
        </div>
      ) : null}

      {progressPercent > 0 ? (
        <>
          <div className="pointer-events-none absolute inset-x-0 bottom-0 h-12 bg-linear-to-t from-black/60 to-transparent" />
          <MediaProgressBar
            value={progressPercent}
            className="absolute right-0 bottom-0 left-0 h-1 bg-black/40"
            fillClassName="bg-primary transition-all duration-300"
          />
        </>
      ) : null}
    </>
  );

  const metadataContent = (
    <>
      <h3 className="truncate text-sm leading-tight font-medium">{title}</h3>
      {subtitle ? (
        <div className="text-muted-foreground text-xs leading-tight">
          {subtitle.split("\n").map((line) => (
            <div key={line} className="truncate">
              {line}
            </div>
          ))}
        </div>
      ) : null}
    </>
  );

  return (
    <div
      className={cn("mpx-tile flex shrink-0 flex-col gap-2", LABEL_WIDTH_CLASSES[shape], className)}
      data-shape={shape}
    >
      <div className={cn("group relative", SIZE_CLASSES[shape])}>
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
              "absolute top-2 right-2 z-20 flex items-center gap-1 transition-opacity duration-150 ease-out",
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
                    className="rounded-full shadow-lg transition-transform duration-150 ease-out active:scale-[0.97]"
                  />
                }
              >
                <MoreHorizontal />
              </MenuTrigger>
              <MenuPopup align="end">
                {onRemoveFromContinueWatching ? (
                  <>
                    <MenuItem variant="destructive" onClick={onRemoveFromContinueWatching}>
                      <Trash2 />
                      Remove from Continue Watching
                    </MenuItem>
                    <MenuSeparator />
                  </>
                ) : null}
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
                {onMarkWatched ? (
                  <MenuItem onClick={onMarkWatched}>
                    <Check />
                    Mark as Watched
                  </MenuItem>
                ) : null}
                {onMarkUnwatched ? (
                  <MenuItem onClick={onMarkUnwatched}>
                    <EyeOff />
                    Mark as Unwatched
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
              </MenuPopup>
            </Menu>
          </div>
        ) : null}

        {onPlay ? (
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
          className={cn(
            "focus-visible:ring-ring flex flex-col gap-1 rounded-sm text-left focus-visible:ring-2 focus-visible:outline-none",
            LABEL_WIDTH_CLASSES[shape],
          )}
        >
          {metadataContent}
        </a>
      ) : (
        <button
          type="button"
          onClick={handleButtonClick}
          className={cn(
            "focus-visible:ring-ring flex cursor-pointer flex-col gap-1 rounded-sm text-left focus-visible:ring-2 focus-visible:outline-none",
            LABEL_WIDTH_CLASSES[shape],
          )}
        >
          {metadataContent}
        </button>
      )}
    </div>
  );
}
