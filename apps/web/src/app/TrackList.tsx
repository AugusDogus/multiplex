/** The songs of an album or a playlist, in order. */
import {
  FileText,
  Info,
  ListEnd,
  ListPlus,
  ListStart,
  MoreHorizontal,
  Volume2,
} from "lucide-react";
import { Format } from "../client/format";
import { Library, type MediaItem } from "../client/library";
import { Button } from "../components/ui/button";
import { Menu, MenuItem, MenuPopup, MenuSeparator, MenuTrigger } from "../components/ui/menu";
import { clock } from "../components/ui/Scrubber";
import { cn } from "../lib/utils";
import { useIsPlaying, usePosterActions } from "./posterActions";
import { songLine } from "./songs";

type TrackListProps = {
  /** Songs of one album go by their own numbers; the ones of a playlist by their place in it. */
  readonly of: "Album" | "Playlist";
  readonly label: string;
  readonly songs: readonly MediaItem[];
  readonly onPlay: (song: MediaItem) => void;
  readonly onSelect: (song: MediaItem) => void;
};

export function TrackList(props: TrackListProps) {
  const { songs } = props;
  const discs = [...new Set(songs.map((song) => song.parentIndex))];
  const hasDiscs = props.of === "Album" && discs.length > 1;
  const row = (song: MediaItem, place: number) => (
    <Track
      // A playlist can hold a song twice.
      key={`${place}-${song.ratingKey}`}
      song={song}
      number={props.of === "Album" ? (song.index ?? place + 1) : place + 1}
      line={props.of === "Album" ? song.originalTitle : songLine(song)}
      onPlay={() => props.onPlay(song)}
      onSelect={() => props.onSelect(song)}
    />
  );
  if (!hasDiscs)
    return (
      <ol className="flex flex-col" aria-label={props.label}>
        {songs.map(row)}
      </ol>
    );
  return (
    <div className="flex flex-col gap-6">
      {discs.map((disc, index) => (
        <section key={disc ?? "none"} className="flex flex-col gap-2">
          <h3 className="text-muted-foreground px-2 text-sm font-medium">
            Disc {disc ?? index + 1}
          </h3>
          <ol className="flex flex-col" aria-label={`${props.label}, disc ${disc ?? index + 1}`}>
            {songs.filter((song) => song.parentIndex === disc).map(row)}
          </ol>
        </section>
      ))}
    </div>
  );
}

function Track(props: {
  readonly song: MediaItem;
  readonly number: number;
  readonly line: string | undefined;
  readonly onPlay: () => void;
  readonly onSelect: () => void;
}) {
  const { song, line } = props;
  const actions = usePosterActions();
  const plays = useIsPlaying()(song);
  const progress = Library.progress(song);
  return (
    <li className="group hover:bg-accent/60 flex items-center gap-1 rounded-lg transition-colors">
      <button
        type="button"
        className="focus-visible:ring-ring flex min-h-12 min-w-0 flex-1 cursor-pointer items-center gap-3 rounded-lg px-2 py-1.5 text-left focus-visible:ring-2 focus-visible:outline-none"
        aria-label={`Play ${song.title}`}
        aria-current={plays ? "true" : undefined}
        onClick={props.onPlay}
      >
        <span className="text-muted-foreground flex w-7 shrink-0 justify-center text-sm tabular-nums">
          {plays ? <Volume2 className="text-primary size-4" aria-hidden="true" /> : props.number}
        </span>
        <span className="flex min-w-0 flex-1 flex-col">
          <span className={cn("truncate text-sm", plays && "font-semibold")}>{song.title}</span>
          {line === undefined || line === "" ? null : (
            <span className="text-muted-foreground truncate text-xs">{line}</span>
          )}
        </span>
        {song.duration === undefined ? null : (
          <span className="text-muted-foreground shrink-0 text-sm tabular-nums">
            {progress === undefined
              ? clock(song.duration / 1000)
              : Format.remainingTime(song.duration, Library.resumeMs(song))}
          </span>
        )}
      </button>
      {actions === null ? null : (
        <Menu>
          <MenuTrigger
            render={
              <Button
                type="button"
                variant="ghost"
                size="icon"
                aria-label={`More options for ${song.title}`}
              />
            }
          >
            <MoreHorizontal />
          </MenuTrigger>
          <MenuPopup align="end">
            {actions.canQueue(song) ? (
              <>
                <MenuItem onClick={() => actions.onQueue(song, "Next")}>
                  <ListStart />
                  Play Next
                </MenuItem>
                <MenuItem onClick={() => actions.onQueue(song, "Last")}>
                  <ListEnd />
                  Add to Queue
                </MenuItem>
              </>
            ) : null}
            <MenuItem onClick={() => actions.onAddToPlaylist(song)}>
              <ListPlus />
              Add to Playlist
            </MenuItem>
            <MenuSeparator />
            <MenuItem onClick={props.onSelect}>
              <Info />
              Details
            </MenuItem>
            <MenuItem onClick={() => actions.onGetInfo(song)}>
              <FileText />
              Get Info
            </MenuItem>
          </MenuPopup>
        </Menu>
      )}
    </li>
  );
}
