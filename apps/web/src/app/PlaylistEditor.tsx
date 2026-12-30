/** Renaming a playlist and moving what is in it. */
import { Result } from "effect";
import { ArrowDown, ArrowUp } from "lucide-react";
import { type FormEvent, useEffect, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import { Facts } from "../client/facts";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { type Playlist, Playlists } from "../client/playlists";
import { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { Input } from "../components/ui/input";
import { ProblemText } from "../components/ui/problem";
import { itemPosterThumb } from "./Home";
import { runResult } from "./run";
import { useServerImage } from "./serverImages";

const directions = ["Up", "Down"] as const;
type Direction = (typeof directions)[number];

type EditorProps = {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly playlist: Playlist;
  readonly items: readonly MediaItem[];
  /** Shows them in another order. */
  readonly onItems: (items: readonly MediaItem[]) => void;
  /** The server may have another order than what is shown. */
  readonly onOutOfDate: () => void;
  readonly onRenamed: ((title: string) => void) | undefined;
};

export function PlaylistEditor(props: EditorProps) {
  const { playlist, items } = props;
  const { move, problem, said, list } = useMoves(props);
  return (
    <div className="flex max-w-3xl flex-col gap-5">
      <Rename {...props} />
      {problem === undefined ? null : <ProblemText problem={problem} />}
      <p role="status" className="sr-only">
        {said}
      </p>
      <ol ref={list} className="flex flex-col gap-2" aria-label={`Order of ${playlist.title}`}>
        {items.map((item, index) => (
          <Row
            key={item.playlistItemID ?? item.ratingKey}
            item={item}
            canMove={(direction) => Playlists.step(items, index, direction) !== undefined}
            onMove={(direction) => move(index, direction)}
          />
        ))}
      </ol>
    </div>
  );
}

/**
 * Moves show at once and are sent one after the other, since each names the item it goes behind.
 * After a refused one the rest is not sent, and the server's own order is read again.
 */
function useMoves({ client, server, playlist, items, onItems, onOutOfDate }: EditorProps) {
  const [problem, setProblem] = useState<Problem>();
  const [said, setSaid] = useState("");
  const list = useRef<HTMLOListElement>(null);
  /** The button that was pressed, which a browser may let go of when its row moves. */
  const pressed = useRef<{ readonly id: number; readonly direction: Direction }>(undefined);
  const sent = useRef<Promise<void>>(Promise.resolve());
  const refusals = useRef(0);

  useEffect(() => {
    if (pressed.current === undefined) return;
    const { id, direction } = pressed.current;
    pressed.current = undefined;
    const buttons = Array.from(
      list.current?.querySelectorAll<HTMLButtonElement>(`[data-item="${id}"] button`) ?? [],
    ).filter((button) => !button.disabled);
    (buttons.find((button) => button.dataset["move"] === direction) ?? buttons[0])?.focus();
  }, [items]);

  function move(index: number, direction: Direction) {
    const step = Playlists.step(items, index, direction);
    const item = items[index];
    if (step === undefined || item === undefined) return;
    pressed.current = { id: step.id, direction };
    setProblem(undefined);
    setSaid(`${item.title} is now ${step.items.indexOf(item) + 1} of ${items.length}.`);
    onItems(step.items);
    const before = refusals.current;
    sent.current = sent.current.then(async () => {
      if (before !== refusals.current) return;
      const result = await runResult(client.movePlaylistItem(server, playlist, step));
      if (Result.isSuccess(result)) return;
      refusals.current += 1;
      setSaid("");
      setProblem(Problem.of(result.failure, { before: `${item.title} was not moved.` }));
      onOutOfDate();
    });
  }

  return { move, problem, said, list };
}

function Rename({ client, server, playlist, onRenamed }: EditorProps) {
  const [title, setTitle] = useState(playlist.title);
  const [state, setState] = useState<"Idle" | "Saving" | Problem>("Idle");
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
    <form className="flex flex-col gap-2" onSubmit={(event) => void rename(event)}>
      <div className="flex items-center gap-2">
        <Input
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

function Row(props: {
  readonly item: MediaItem;
  readonly canMove: (direction: Direction) => boolean;
  readonly onMove: (direction: Direction) => void;
}) {
  const { item } = props;
  const thumb = useServerImage(itemPosterThumb(item), 96, 144);
  return (
    <li
      data-item={item.playlistItemID}
      className="bg-card/60 flex items-center gap-3 rounded-xl border p-2"
    >
      <div className="bg-muted h-14 w-10 shrink-0 overflow-hidden rounded">
        {thumb === undefined ? null : <img src={thumb} alt="" className="size-full object-cover" />}
      </div>
      <p className="min-w-0 flex-1 truncate text-sm">{Facts.name(item)}</p>
      <div className="flex items-center gap-1">
        {directions.map((direction) => (
          <Button
            key={direction}
            type="button"
            variant="ghost"
            size="icon"
            className="max-lg:size-11"
            data-move={direction}
            aria-label={`Move ${item.title} ${direction.toLowerCase()}`}
            disabled={!props.canMove(direction)}
            onClick={() => props.onMove(direction)}
          >
            {direction === "Up" ? <ArrowUp /> : <ArrowDown />}
          </Button>
        ))}
      </div>
    </li>
  );
}
