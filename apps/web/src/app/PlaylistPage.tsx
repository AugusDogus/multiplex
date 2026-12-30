/** The page of one playlist. */
import { Result } from "effect";
import { ArrowLeft } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import type { Playlist } from "../client/playlists";
import { Problem } from "../client/problem";
import { Button } from "../components/ui/button";
import { LoadFailed } from "../components/ui/problem";
import { type ItemActions, ListView, playlistShape } from "./LibraryView";
import { ListHeader } from "./ListHeader";
import { runResult } from "./run";

export function PlaylistPage(
  props: ItemActions & {
    readonly client: WebClient;
    readonly server: VerifiedServer;
    readonly ratingKey: string;
    /** What its address calls it. */
    readonly title: string;
    /** The playlist as this tab last saw it. An address has only its name. */
    readonly known: Playlist | undefined;
    readonly onKnown: (playlist: Playlist) => void;
    readonly onBack: () => void;
    readonly onDeleted: () => void;
    readonly onRenamed: (title: string) => void;
    /** What is in it, once that is known. */
    readonly onLoaded: (items: readonly MediaItem[]) => void;
  },
) {
  const { client, server, ratingKey } = props;
  const [playlist, setPlaylist] = useState(props.known);
  const [problem, setProblem] = useState<Problem>();
  const [attempt, setAttempt] = useState(0);
  const onKnown = useRef(props.onKnown);
  onKnown.current = props.onKnown;

  useEffect(() => {
    let cancelled = false;
    setProblem(undefined);
    void runResult(client.playlist(server, ratingKey)).then((result) => {
      if (cancelled) return;
      if (Result.isFailure(result)) return setProblem(Problem.of(result.failure));
      setPlaylist(result.success);
      onKnown.current(result.success);
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, ratingKey, attempt]);

  if (playlist !== undefined)
    return (
      <ListView
        client={client}
        server={server}
        list={{ kind: "Playlist", playlist }}
        heading="h1"
        shape={playlistShape[playlist.playlistType]}
        onBack={props.onBack}
        onDeleted={props.onDeleted}
        onRenamed={(title) => {
          const renamed = { ...playlist, title };
          setPlaylist(renamed);
          props.onKnown(renamed);
          props.onRenamed(title);
        }}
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
        // Songs are a list and films are posters. Until it is known which, only its head is drawn.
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
      ) : (
        <LoadFailed
          what={props.title}
          problem={problem}
          onRetry={() => setAttempt((tries) => tries + 1)}
        />
      )}
    </section>
  );
}
