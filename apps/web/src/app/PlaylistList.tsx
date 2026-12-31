/** What is in a playlist, in its order: played, opened, moved and taken out right in the list. */
import { Result } from "effect";
import {
  ArrowDown,
  ArrowUp,
  Check,
  Film,
  GripVertical,
  ListX,
  MoreHorizontal,
  Play,
} from "lucide-react";
import {
  type FormEvent,
  type KeyboardEvent,
  memo,
  type PointerEvent,
  useCallback,
  useEffect,
  useRef,
  useState,
} from "react";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { type Playlist, Playlists } from "../client/playlists";
import { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { Input } from "../components/ui/input";
import { Menu, MenuItem, MenuPopup, MenuSeparator, MenuTrigger } from "../components/ui/menu";
import { ProblemText } from "../components/ui/problem";
import { clock } from "../components/ui/Scrubber";
import { MediaProgressBar } from "../components/v1/MediaProgressBar";
import { TitleMenuItems } from "../components/v1/TitleMenu";
import { cn } from "../lib/utils";
import { useTitleActions } from "./Home";
import { InAppLink } from "./inAppLink";
import { rowPicture } from "./itemPictures";
import { itemLine } from "./itemWords";
import type { ItemActions } from "./LibraryView";
import { useNearViewport } from "./nearViewport";
import { useRowDrag } from "./rowDrag";
import { runResult } from "./run";
import { Picture, useServerHref, useServerPicture } from "./serverImages";
import { usePageCache } from "./warm";

/** How a playlist that can be changed is changed. */
export type PlaylistEdits = {
  /** The one at `from` goes to the place `to`. Whether it can. */
  readonly onMove: (from: number, to: number) => boolean;
  readonly onRemove: (index: number) => void;
};

/** Edits show at once. One that the server refuses is taken back, and `onEdited` hears why. */
export function usePlaylistEdits(options: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  /** Undefined for one that nobody can change. */
  readonly playlist: Playlist | undefined;
  readonly items: readonly MediaItem[];
  /** With nothing when an edit begins: what was said of an earlier one is over. */
  readonly onEdited: ((problem: Problem | undefined) => void) | undefined;
}): PlaylistEdits | undefined {
  const { client, server, playlist, items, onEdited } = options;
  const { editPlaylist } = usePageCache();
  if (playlist === undefined) return undefined;

  async function edit(
    next: readonly MediaItem[],
    request: ReturnType<WebClient["movePlaylistItem"]>,
    refused: string,
  ) {
    if (playlist === undefined) return;
    onEdited?.(undefined);
    const result = await editPlaylist(playlist.ratingKey, next, () => runResult(request));
    if (result !== undefined && Result.isFailure(result))
      onEdited?.(Problem.of(result.failure, { before: refused }));
  }

  return {
    onMove: (from, to) => {
      const step = Playlists.step(items, from, to);
      const title = items[from]?.title;
      if (step === undefined || title === undefined) return false;
      const request = client.movePlaylistItem(server, playlist, step);
      void edit(step.items, request, `${title} was not moved, and is back in its place.`);
      return true;
    },
    onRemove: (index) => {
      const item = items[index];
      if (item?.playlistItemID === undefined) return;
      const request = client.removePlaylistItem(server, playlist, item.playlistItemID);
      void edit(
        items.toSpliced(index, 1),
        request,
        `${item.title} was not removed, and is still in ${playlist.title}.`,
      );
    },
  };
}

type Change =
  | { readonly kind: "Move"; readonly to: (from: number, last: number) => number }
  | { readonly kind: "Remove" };

const up: Change = { kind: "Move", to: (from) => from - 1 };
const down: Change = { kind: "Move", to: (from) => from + 1 };
const keyChanges = new Map<string, Change>([
  ["ArrowUp", up],
  ["ArrowDown", down],
  ["Home", { kind: "Move", to: () => 0 }],
  ["End", { kind: "Move", to: (_, last) => last }],
]);

const howToMove = "how-to-move";

export function PlaylistList(
  props: ItemActions & {
    readonly title: string;
    readonly items: readonly MediaItem[];
    readonly edits: PlaylistEdits | undefined;
  },
) {
  const { title, items, edits } = props;
  const [said, setSaid] = useState("");
  /** The row that the keyboard goes on from, and which of its buttons. */
  const goesOn = useRef<{ readonly at: number; readonly button: "move" | "menu" }>(undefined);
  const { list, grab, letGo } = useRowDrag((from, to) => {
    if (edits?.onMove(from, to) === true) sayMoved(from, to);
  });
  const isWide = items.some((item) => rowPicture(item).shape === "still");

  const sayMoved = (from: number, to: number) =>
    setSaid(`${items[from]?.title} is now ${to + 1} of ${items.length}.`);

  function change(item: MediaItem, what: Change, button: "move" | "menu") {
    const index = items.indexOf(item);
    if (index === -1 || edits === undefined) return;
    if (what.kind === "Remove") {
      goesOn.current = { at: Math.min(index, items.length - 2), button };
      edits.onRemove(index);
      setSaid(`${item.title} is no longer in ${title}.`);
      return;
    }
    const to = what.to(index, items.length - 1);
    goesOn.current = { at: to, button };
    if (edits.onMove(index, to)) sayMoved(index, to);
    else goesOn.current = undefined;
  }

  // The same functions each time, so that only the rows that change are drawn.
  const latest = useRef({ change, page: props });
  latest.current = { change, page: props };
  const [stable] = useState(() => ({
    onChange: (item: MediaItem, what: Change, button: "move" | "menu") =>
      latest.current.change(item, what, button),
    onSelect: (item: MediaItem) => latest.current.page.onSelect(item, latest.current.page.items),
    onPlay: (item: MediaItem) => latest.current.page.onPlay?.(item, latest.current.page.items),
    onWatchTogether: (item: MediaItem) => latest.current.page.onWatchTogether?.(item),
  }));

  useEffect(() => {
    letGo();
    if (goesOn.current === undefined) return;
    const { at, button } = goesOn.current;
    goesOn.current = undefined;
    const row = list.current?.children[at];
    // A browser may let go of a button whose row moves.
    row?.querySelector<HTMLButtonElement>(`[data-row="${button}"]`)?.focus({ preventScroll: true });
    row?.scrollIntoView({ block: "nearest" });
  }, [items]);

  return (
    <>
      <p role="status" className="sr-only">
        {said}
      </p>
      {edits === undefined ? null : (
        <p id={howToMove} hidden>
          Drag it, or press the up and down arrow keys, Home or End.
        </p>
      )}
      <ol ref={list} className="relative flex flex-col" aria-label={`${title} items`}>
        {items.map((item, index) => (
          <Row
            key={item.playlistItemID ?? `${index}-${item.ratingKey}`}
            item={item}
            number={index + 1}
            isWide={isWide}
            isFirst={index === 0}
            isLast={index === items.length - 1}
            canEdit={edits !== undefined && item.playlistItemID !== undefined}
            onGrab={grab}
            onChange={stable.onChange}
            onSelect={stable.onSelect}
            onPlay={props.onPlay && stable.onPlay}
            onWatchTogether={props.onWatchTogether && stable.onWatchTogether}
          />
        ))}
      </ol>
    </>
  );
}

const pictureBox = {
  still: "aspect-video w-20 sm:w-24",
  poster: "aspect-2/3 w-10 sm:w-12",
  square: "aspect-square w-10 sm:w-12",
} as const;

/** Memoized: a playlist can hold hundreds, and moving one changes few of them. */
const Row = memo(function Row(
  props: ItemActions & {
    readonly item: MediaItem;
    readonly number: number;
    /** Whether there is a still in the list, which posters then line up with. */
    readonly isWide: boolean;
    readonly isFirst: boolean;
    readonly isLast: boolean;
    readonly canEdit: boolean;
    readonly onGrab: (event: PointerEvent<HTMLElement>) => void;
    readonly onChange: (item: MediaItem, what: Change, button: "move" | "menu") => void;
  },
) {
  const { item, canEdit, isFirst, isLast, onChange } = props;
  const [row, near] = useNearViewport<HTMLLIElement>();
  const hrefOf = useServerHref();
  const actions = useTitleActions(item, props);
  const { path, shape } = rowPicture(item);
  const picture = useServerPicture(
    path,
    shape === "still" ? 192 : 96,
    shape === "poster" ? 144 : 108,
    near,
  );
  const line = itemLine(item);
  const progress = Library.progress(item);
  const isWatched = Library.isWatched(item);
  const canMove = canEdit && !(isFirst && isLast);
  const open = useCallback(() => props.onSelect(item), [props.onSelect, item]);

  function moveByKey(event: KeyboardEvent) {
    const what = keyChanges.get(event.key);
    if (what === undefined) return;
    event.preventDefault();
    onChange(item, what, "move");
  }

  return (
    <li
      ref={row}
      className="group hover:bg-accent/60 data-dragged:bg-accent relative flex scroll-my-32 items-center gap-2 rounded-lg py-1.5 pr-1 transition-colors data-dragged:z-20 data-dragged:shadow-lg sm:gap-3"
    >
      {canMove ? (
        <button
          type="button"
          data-row="move"
          aria-label={`Move ${item.title}`}
          aria-describedby={howToMove}
          className="text-muted-foreground hover:text-foreground focus-visible:ring-ring z-10 -mr-2 flex w-8 shrink-0 cursor-grab touch-none items-center justify-center self-stretch rounded-lg outline-none select-none focus-visible:ring-2 active:cursor-grabbing max-sm:-ml-3 sm:-mr-3 pointer-coarse:w-11"
          onPointerDown={props.onGrab}
          onKeyDown={moveByKey}
        >
          <GripVertical className="size-4" aria-hidden="true" />
        </button>
      ) : null}
      <span className="text-muted-foreground min-w-7 shrink-0 text-center text-sm tabular-nums">
        {props.number}
      </span>
      <div className={cn("flex shrink-0 justify-center", props.isWide && "w-20 sm:w-24")}>
        <div className={cn("bg-muted relative overflow-hidden rounded", pictureBox[shape])}>
          <Picture
            of={picture}
            alt=""
            icon={<Film className="text-muted-foreground size-4 opacity-40" aria-hidden="true" />}
          />
          {progress === undefined ? null : (
            <MediaProgressBar
              value={progress * 100}
              className="absolute inset-x-1 bottom-1 h-1 overflow-hidden rounded-full bg-black/60"
              fillClassName="bg-white"
            />
          )}
          {actions.onPlay === undefined ? null : (
            <button
              type="button"
              aria-label={`Play ${item.title}`}
              onClick={actions.onPlay}
              className="absolute inset-0 z-10 hidden cursor-pointer items-center justify-center bg-black/60 text-white opacity-0 outline-none group-hover:opacity-100 focus-visible:opacity-100 md:pointer-fine:flex"
            >
              <Play className="size-5 fill-current" aria-hidden="true" />
            </button>
          )}
        </div>
      </div>
      <div className="flex min-w-0 flex-1 flex-col gap-0.5 sm:flex-row sm:items-center sm:gap-4">
        <div className="flex min-w-0 flex-1 flex-col">
          <a
            href={hrefOf({ kind: "Item", ratingKey: item.ratingKey })}
            onClick={(event) => InAppLink.follow(event, open)}
            // All of the row that is not a button of its own.
            className="focus-visible:after:ring-ring line-clamp-2 text-sm font-medium wrap-anywhere outline-none after:absolute sm:line-clamp-1 after:inset-0 after:rounded-lg focus-visible:after:ring-2"
          >
            {item.title}
          </a>
          {line === "" ? null : (
            <span className="text-muted-foreground truncate text-xs">{line}</span>
          )}
        </div>
        <div className="text-muted-foreground flex shrink-0 items-center gap-2 text-xs tabular-nums sm:flex-col sm:items-end sm:gap-0.5">
          {item.duration === undefined ? null : (
            <span className="sm:text-sm">
              {item.type === "track" ? clock(item.duration / 1000) : Format.duration(item.duration)}
            </span>
          )}
          {progress !== undefined && item.duration !== undefined ? (
            <span>{Format.remainingTime(item.duration, Library.resumeMs(item))}</span>
          ) : isWatched ? (
            <span className="flex items-center gap-1">
              <Check className="size-3" aria-hidden="true" />
              Watched
            </span>
          ) : null}
        </div>
      </div>
      <div className="z-10 shrink-0">
        {near ? (
          <Menu>
            <MenuTrigger
              render={
                <Button
                  type="button"
                  variant="ghost"
                  size="icon"
                  data-row="menu"
                  aria-label={`Options for ${item.title}`}
                />
              }
            >
              <MoreHorizontal />
            </MenuTrigger>
            <MenuPopup align="end">
              <TitleMenuItems {...actions} onOpen={open} />
              {canEdit ? (
                <>
                  <MenuSeparator />
                  {isFirst ? null : (
                    <MenuItem onClick={() => onChange(item, up, "menu")}>
                      <ArrowUp />
                      Move Up
                    </MenuItem>
                  )}
                  {isLast ? null : (
                    <MenuItem onClick={() => onChange(item, down, "menu")}>
                      <ArrowDown />
                      Move Down
                    </MenuItem>
                  )}
                  <MenuItem
                    variant="destructive"
                    onClick={() => onChange(item, { kind: "Remove" }, "menu")}
                  >
                    <ListX />
                    Remove from Playlist
                  </MenuItem>
                </>
              ) : null}
            </MenuPopup>
          </Menu>
        ) : (
          <div className="size-9 sm:size-8" />
        )}
      </div>
    </li>
  );
});

/** Its name, to be changed. */
export function PlaylistName(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly playlist: Playlist;
  readonly onRenamed: ((title: string) => void) | undefined;
}) {
  const { client, server, playlist, onRenamed } = props;
  const [title, setTitle] = useState(playlist.title);
  const [state, setState] = useState<"Idle" | "Saving" | Problem>("Idle");
  const field = useRef<HTMLInputElement>(null);
  useEffect(() => field.current?.select(), []);
  const wanted = title.trim();

  async function rename(event: FormEvent) {
    event.preventDefault();
    if (wanted === "" || wanted === playlist.title || state === "Saving") return;
    setState("Saving");
    const result = await runResult(client.renamePlaylist(server, playlist, wanted));
    if (Result.isFailure(result))
      return setState(Problem.of(result.failure, { before: `${playlist.title} was not renamed.` }));
    setState("Idle");
    onRenamed?.(wanted);
  }

  return (
    <form className="flex max-w-3xl flex-col gap-2" onSubmit={(event) => void rename(event)}>
      <div className="flex items-center gap-2">
        <Input
          ref={field}
          aria-label="Playlist name"
          value={title}
          maxLength={255}
          onChange={(event) => setTitle(event.target.value)}
        />
        <Button
          type="submit"
          variant="outline"
          loading={state === "Saving"}
          disabled={wanted === "" || wanted === playlist.title}
        >
          Rename
        </Button>
      </div>
      {typeof state === "string" ? null : <ProblemText problem={state} />}
    </form>
  );
}
