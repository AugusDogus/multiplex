import { ChevronRight, CirclePlay, Play, RotateCcw, Trash2, Users } from "lucide-react";
import { useState } from "react";
import { itemPosterThumb } from "~/app/itemPictures";
import { useServerImage } from "~/app/serverImages";
import { Format } from "~/client/format";
import { Library, type MediaItem } from "~/client/library";
import { Badge } from "~/components/ui/badge";
import { Button } from "~/components/ui/button";
import {
  Dialog,
  DialogDescription,
  DialogHeader,
  DialogPopup,
  DialogTitle,
} from "~/components/ui/dialog";
import {
  Drawer,
  DrawerDescription,
  DrawerHeader,
  DrawerPopup,
  DrawerTitle,
} from "~/components/ui/drawer";
import { useMediaQuery } from "~/hooks/use-media-query";
import { MediaProgressBar } from "./MediaProgressBar";

const dayMs = 24 * 60 * 60 * 1000;
const midnight = (ms: number) => new Date(ms).setHours(0, 0, 0, 0);

/** On which day it was last watched, by the viewer's own calendar. */
export function lastWatched(item: MediaItem, now: number): string | undefined {
  if (item.lastViewedAt === undefined) return undefined;
  const at = item.lastViewedAt * 1000;
  // Rounded, since a day is an hour longer or shorter when the clocks change.
  const days = Math.round((midnight(now) - midnight(at)) / dayMs);
  if (days <= 0) return "Watched today";
  if (days === 1) return "Watched yesterday";
  if (days < 7) return `Watched ${days} days ago`;
  const sameYear = new Date(at).getFullYear() === new Date(now).getFullYear();
  return `Watched ${new Date(at).toLocaleDateString(undefined, {
    month: "short",
    day: "numeric",
    ...(sameYear ? {} : { year: "numeric" }),
  })}`;
}

export interface ContinueWatchingDrawerProps {
  readonly item: MediaItem | null;
  readonly open: boolean;
  readonly onOpenChange: (open: boolean) => void;
  readonly serverName: string;
  readonly onPlay: (item: MediaItem) => void;
  /** Plays from the start. */
  readonly onRestart: (item: MediaItem) => void;
  readonly onWatchTogether?: ((item: MediaItem) => void) | undefined;
  readonly onViewDetails: (item: MediaItem) => void;
  readonly onRemove?: ((item: MediaItem) => void) | undefined;
}

export function ContinueWatchingDrawer({
  item,
  open,
  onOpenChange,
  serverName,
  onPlay,
  onRestart,
  onWatchTogether,
  onViewDetails,
  onRemove,
}: ContinueWatchingDrawerProps) {
  const thumb = item ? itemPosterThumb(item) : undefined;
  const imageSrc = useServerImage(thumb);
  const [removing, setRemoving] = useState(false);
  // From the bottom, where a thumb is, on a phone; in the middle of a tablet.
  const isTablet = useMediaQuery("md");

  if (!item) return null;

  const isEpisode = item.type === "episode";
  const mainTitle = isEpisode && item.grandparentTitle ? item.grandparentTitle : item.title;
  const episodeCode = isEpisode ? Library.episodeCode(item) : undefined;
  const episodeTitle = isEpisode ? item.title : undefined;
  const progressRatio = Library.progress(item);
  const progressPercent =
    progressRatio !== undefined && progressRatio > 0 ? Math.min(progressRatio * 100, 100) : 0;
  const hasProgress = progressPercent > 0;
  const resumeMs = Library.resumeMs(item);
  const remaining =
    resumeMs > 0 && item.duration && resumeMs < item.duration
      ? Format.remainingTime(item.duration, resumeMs)
      : undefined;
  const durationLabel = item.duration ? Format.duration(item.duration) : undefined;

  const chips = [
    isEpisode ? "Episode" : item.type === "movie" ? "Movie" : undefined,
    episodeCode && episodeCode.length > 0 ? episodeCode : undefined,
    item.year !== undefined ? String(item.year) : undefined,
    item.contentRating,
    durationLabel,
  ].filter((v): v is string => v !== undefined);

  const watchedOn = lastWatched(item, Date.now());
  const place = [item.librarySectionTitle, serverName].filter(Boolean).join(" · ");
  const canPlay = Library.isPlayable(item);
  const canTogether = canPlay && ["movie", "episode", "clip"].includes(item.type);

  function handlePlay() {
    if (!item) return;
    onOpenChange(false);
    onPlay(item);
  }

  function handleRestart() {
    if (!item) return;
    onOpenChange(false);
    onRestart(item);
  }

  function handleWatchTogether() {
    if (!item || !onWatchTogether) return;
    onOpenChange(false);
    onWatchTogether(item);
  }

  function handleDetails() {
    if (!item) return;
    onOpenChange(false);
    onViewDetails(item);
  }

  function handleRemove() {
    if (!item || !onRemove) return;
    setRemoving(true);
    onRemove(item);
    setRemoving(false);
    onOpenChange(false);
  }

  const about = `Continue Watching options for ${mainTitle}.`;
  const content = (
    <div className="flex min-h-0 flex-col gap-5 px-4 pt-3 pb-[calc(env(safe-area-inset-bottom)+1.25rem)] md:overflow-y-auto md:p-5">
      <div className="flex items-start gap-4">
        <div className="bg-muted ring-border/60 relative h-[108px] w-[72px] shrink-0 overflow-hidden rounded-lg shadow-md ring-1">
          {imageSrc ? (
            <img src={imageSrc} alt="" className="size-full object-cover" decoding="async" />
          ) : (
            <div className="flex size-full items-center justify-center">
              <CirclePlay className="text-muted-foreground size-8" />
            </div>
          )}
          {hasProgress ? (
            <>
              <div className="pointer-events-none absolute inset-x-0 bottom-0 h-8 bg-linear-to-t from-black/60 to-transparent" />
              <MediaProgressBar
                value={progressPercent}
                className="absolute right-0 bottom-0 left-0 h-1 bg-black/40"
                fillClassName="bg-primary"
              />
            </>
          ) : null}
        </div>

        <div className="flex min-w-0 flex-1 flex-col justify-center gap-1.5">
          {chips.length > 0 ? (
            <div className="flex flex-wrap gap-1.5">
              {chips.map((chip) => (
                <Badge key={chip} variant="secondary" className="text-[11px] font-normal">
                  {chip}
                </Badge>
              ))}
            </div>
          ) : null}
          <h2 className="text-foreground text-lg leading-tight font-semibold tracking-tight">
            {mainTitle}
          </h2>
          {episodeTitle ? (
            <p className="text-foreground/80 line-clamp-2 text-sm leading-5">{episodeTitle}</p>
          ) : null}
          {watchedOn ? <p className="text-muted-foreground text-xs">{watchedOn}</p> : null}
        </div>
      </div>

      {hasProgress ? (
        <div className="bg-muted/60 ring-border/50 rounded-xl p-3 ring-1">
          <div className="mb-2 flex items-baseline justify-between gap-3">
            <span className="text-foreground text-sm font-medium">
              {remaining ?? "In progress"}
            </span>
            <span className="text-muted-foreground text-sm">{Math.round(progressPercent)}%</span>
          </div>
          <MediaProgressBar
            value={progressPercent}
            className="bg-background/80 h-2 overflow-hidden rounded-full"
            fillClassName="bg-primary transition-all duration-300"
          />
        </div>
      ) : null}

      {item.summary ? (
        <p className="text-foreground/80 line-clamp-3 text-sm leading-6">{item.summary}</p>
      ) : null}

      <div className="flex flex-col gap-2.5">
        <Button onClick={handlePlay} className="min-h-11 w-full" disabled={!canPlay}>
          <Play className="size-4 fill-current" />
          {hasProgress ? "Resume" : "Play"}
        </Button>

        <div className="flex flex-wrap gap-2.5 *:min-w-[40%] *:flex-1">
          {hasProgress && canPlay ? (
            <Button variant="outline" onClick={handleRestart} className="min-h-11">
              <RotateCcw className="size-4" />
              Restart
            </Button>
          ) : null}
          {canTogether && onWatchTogether ? (
            <Button variant="outline" onClick={handleWatchTogether} className="min-h-11">
              <Users className="size-4" />
              Watch Together
            </Button>
          ) : null}
          <Button variant="outline" onClick={handleDetails} className="min-h-11">
            Details
            <ChevronRight className="size-4" />
          </Button>
        </div>
      </div>

      {onRemove ? (
        <Button
          variant="ghost"
          onClick={handleRemove}
          loading={removing}
          className="text-muted-foreground hover:text-destructive min-h-11 w-full"
        >
          <Trash2 className="size-4" />
          Remove from Continue Watching
        </Button>
      ) : null}

      <p className="text-muted-foreground text-center text-xs">{place}</p>
    </div>
  );

  if (isTablet)
    return (
      <Dialog open={open} onOpenChange={onOpenChange}>
        <DialogPopup className="max-w-md" showCloseButton={false}>
          <DialogHeader className="sr-only">
            <DialogTitle>{mainTitle}</DialogTitle>
            <DialogDescription>{about}</DialogDescription>
          </DialogHeader>
          {content}
        </DialogPopup>
      </Dialog>
    );
  return (
    <Drawer open={open} onOpenChange={onOpenChange}>
      <DrawerPopup className="max-h-[85vh]" showBar>
        <DrawerHeader className="sr-only">
          <DrawerTitle>{mainTitle}</DrawerTitle>
          <DrawerDescription>{about}</DrawerDescription>
        </DrawerHeader>
        {content}
      </DrawerPopup>
    </Drawer>
  );
}
