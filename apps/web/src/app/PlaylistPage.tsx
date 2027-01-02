/** The page of one playlist. */
import { ArrowLeft } from "lucide-react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import type { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { LoadFailed } from "../components/ui/problem";
import { type ItemActions, ListView, playlistShape } from "./LibraryView";
import { useKept } from "./kept";
import { ListHeader } from "./ListHeader";
import { PlaylistSkelly } from "./pageSkeletons";
import { usePageCache } from "./warm";

export function PlaylistPage(
  props: ItemActions & {
    readonly client: WebClient;
    readonly server: VerifiedServer;
    readonly ratingKey: string;
    /** What its address calls it. */
    readonly title: string;
    readonly onBack: () => void;
    readonly onDeleted: () => void;
    readonly onRenamed: (title: string) => void;
    /** Its titles were moved or removed: with why, when that did not work. */
    readonly onEdited: (problem: Problem | undefined) => void;
    /** What is in it, once that is known. */
    readonly onLoaded: (items: readonly MediaItem[]) => void;
  },
) {
  const { client, server, ratingKey } = props;
  const cache = usePageCache();
  const { state, retry } = useKept(
    cache.playlist,
    ratingKey,
    () => client.playlist(server, ratingKey),
    "All",
  );
  const playlist = state.kind === "Loaded" ? state.value : undefined;
  const problem = state.kind === "Failed" ? state.problem : undefined;

  if (playlist !== undefined)
    return (
      <ListView
        client={client}
        server={server}
        list={{ kind: "Playlist", playlist }}
        heading="h1"
        shape={playlistShape[playlist.playlistType]}
        onBack={props.onBack}
        onDeleted={() => {
          cache.playlistDeleted(ratingKey);
          props.onDeleted();
        }}
        onRenamed={(title) => {
          cache.playlistRenamed(ratingKey, title);
          props.onRenamed(title);
        }}
        onEdited={props.onEdited}
        onLoaded={props.onLoaded}
        onSelect={props.onSelect}
        onPlay={props.onPlay}
        onWatchTogether={props.onWatchTogether}
      />
    );

  return (
    <section className="flex flex-col gap-5" aria-label={props.title}>
      <Button
        type="button"
        variant="ghost"
        size="sm"
        className="-ml-2.5 self-start"
        onClick={props.onBack}
      >
        <ArrowLeft className="size-4" />
        Back
      </Button>
      {problem === undefined ? (
        <>
          <ListHeader
            about={{
              kind: "Playlist",
              title: props.title,
              cover: undefined,
              shape: "square",
              backdrop: undefined,
              summary: undefined,
              route: undefined,
            }}
            server={server}
            heading="h1"
            items={undefined}
            onPlay={props.onPlay}
          />
          {/* Whether these are songs, films or photos is not known yet. */}
          <PlaylistSkelly count={undefined} label={`Loading ${props.title}`} />
        </>
      ) : (
        <LoadFailed what={props.title} problem={problem} onRetry={retry} />
      )}
    </section>
  );
}
