import { Result } from "effect";
import { Check, ListPlus, Plus } from "lucide-react";
import { type FormEvent, useEffect, useState } from "react";
import { runResult } from "~/app/run";
import type { VerifiedServer } from "~/client/discovery";
import { Format } from "~/client/format";
import type { WebClient } from "~/client/index";
import type { MediaItem } from "~/client/library";
import { type Playlist, Playlists } from "~/client/playlists";
import { Button } from "~/components/ui/button";
import {
  Dialog,
  DialogDescription,
  DialogHeader,
  DialogPanel,
  DialogPopup,
  DialogTitle,
} from "~/components/ui/dialog";
import { Input } from "~/components/ui/input";
import { Problem } from "~/client/problem";
import { ProblemText } from "~/components/ui/problem";
import { Spinner } from "~/components/ui/spinner";

export interface AddToPlaylistDialogProps {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly item: MediaItem | null;
  readonly open: boolean;
  readonly onOpenChange: (open: boolean) => void;
  readonly onAdded?: ((message: string) => void) | undefined;
}

export function AddToPlaylistDialog({
  client,
  server,
  item,
  open,
  onOpenChange,
  onAdded,
}: AddToPlaylistDialogProps) {
  const [playlists, setPlaylists] = useState<readonly Playlist[]>([]);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<Problem | null>(null);
  const [savingId, setSavingId] = useState<string | null>(null);
  const [addedId, setAddedId] = useState<string | null>(null);
  const [newTitle, setNewTitle] = useState("");
  const [creating, setCreating] = useState(false);

  const expectedType = item ? Playlists.typeOf(item) : undefined;

  useEffect(() => {
    if (!open || !item || !expectedType) return;
    let cancelled = false;
    setLoading(true);
    setError(null);
    setAddedId(null);
    setNewTitle("");
    runResult(client.playlists(server)).then((result) => {
      if (cancelled) return;
      setLoading(false);
      if (Result.isSuccess(result)) {
        setPlaylists(Playlists.accepting(result.success, item));
      } else {
        setError(Problem.of(result.failure, { before: "Could not load your playlists." }));
      }
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, item, expectedType, open]);

  async function addToExisting(playlist: Playlist) {
    if (!item) return;
    setSavingId(playlist.ratingKey);
    setError(null);
    const result = await runResult(client.addToPlaylist(server, playlist, item));
    setSavingId(null);
    if (Result.isFailure(result)) {
      setError(
        Problem.of(result.failure, {
          before: `${item.title} was not added to ${playlist.title}.`,
        }),
      );
      return;
    }
    setAddedId(playlist.ratingKey);
    onAdded?.(`Added "${item.title}" to ${playlist.title}.`);
  }

  async function createNew(event: FormEvent) {
    event.preventDefault();
    const title = newTitle.trim();
    if (!item || !expectedType || title.length === 0) return;
    setCreating(true);
    setError(null);
    const result = await runResult(client.createPlaylist(server, title, item));
    setCreating(false);
    if (Result.isFailure(result)) {
      setError(Problem.of(result.failure, { before: `${title} was not created.` }));
      return;
    }
    setPlaylists((now) => [result.success, ...now]);
    setNewTitle("");
    setAddedId(result.success.ratingKey);
    onAdded?.(`Created "${result.success.title}" with "${item.title}".`);
  }

  return (
    <Dialog open={open} onOpenChange={onOpenChange}>
      <DialogPopup className="max-h-[85vh] sm:max-w-md">
        <DialogHeader>
          <DialogTitle>Add to Playlist</DialogTitle>
          <DialogDescription className="line-clamp-1">{item?.title ?? ""}</DialogDescription>
        </DialogHeader>

        <DialogPanel className="flex flex-col gap-4">
          <form onSubmit={(e) => void createNew(e)} className="flex items-center gap-2">
            <Input
              aria-label="New playlist title"
              placeholder="New playlist name"
              value={newTitle}
              onChange={(e) => setNewTitle(e.target.value)}
            />
            <Button type="submit" loading={creating} disabled={newTitle.trim() === ""}>
              <Plus className="size-4" />
              Create
            </Button>
          </form>

          {error ? <ProblemText problem={error} /> : null}

          {loading ? (
            <div className="flex items-center justify-center py-6">
              <Spinner className="size-5" />
            </div>
          ) : playlists.length === 0 ? (
            <p className="text-muted-foreground py-4 text-center text-sm">
              No existing playlists yet. Create one above.
            </p>
          ) : (
            <ul className="flex flex-col gap-1">
              {playlists.map((playlist) => {
                const isSaving = savingId === playlist.ratingKey;
                const isAdded = addedId === playlist.ratingKey;
                return (
                  <li key={playlist.ratingKey}>
                    <button
                      type="button"
                      disabled={isSaving}
                      onClick={() => void addToExisting(playlist)}
                      className="hover:bg-accent active:bg-accent/80 flex w-full cursor-pointer items-center justify-between gap-3 rounded-lg px-3 py-2.5 text-left text-sm transition-colors disabled:opacity-60"
                    >
                      <div className="flex min-w-0 items-center gap-2.5">
                        <ListPlus className="text-muted-foreground size-4 shrink-0" />
                        <div className="min-w-0">
                          <div className="truncate font-medium">{playlist.title}</div>
                          {playlist.leafCount !== undefined ? (
                            <div className="text-muted-foreground text-xs">
                              {Format.itemCount(playlist.leafCount)}
                            </div>
                          ) : null}
                        </div>
                      </div>
                      {isSaving ? (
                        <Spinner className="size-4 shrink-0" />
                      ) : isAdded ? (
                        <Check className="text-primary size-4 shrink-0" />
                      ) : null}
                    </button>
                  </li>
                );
              })}
            </ul>
          )}
        </DialogPanel>
      </DialogPopup>
    </Dialog>
  );
}
