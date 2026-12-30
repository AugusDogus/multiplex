/** The top of a collection's or a playlist's page: its cover, what is in it, and Play. */
import { Play, Shuffle } from "lucide-react";
import type { ReactNode } from "react";
import type { VerifiedServer } from "../client/discovery";
import { Library, type MediaItem } from "../client/library";
import { PlayList } from "../client/playList";
import { Badge } from "../components/ui/badge";
import { Button } from "../components/ui/button";
import { HeroFrame, Poster, type PosterShape, worded, words } from "./Hero";
import type { Route } from "./router";
import { useServerImage, useServerPicture } from "./serverImages";
import { ShareButton } from "./ShareButton";

export type ListAbout = {
  readonly kind: "Collection" | "Playlist";
  readonly title: string;
  readonly cover: string | undefined;
  readonly shape: PosterShape;
  /** Only a collection has art; a playlist's cover would be stretched over the page. */
  readonly backdrop: string | undefined;
  readonly summary: string | undefined;
  /** What to share. A playlist belongs to one account, so nobody else could open it. */
  readonly route: Route | undefined;
};

export function ListHeader(props: {
  readonly about: ListAbout;
  readonly server: VerifiedServer;
  /** `h1` when the list is a page of its own. */
  readonly heading: "h1" | "h2";
  /** What is in it, once that is known. */
  readonly items: readonly MediaItem[] | undefined;
  readonly onPlay: ((item: MediaItem, list?: readonly MediaItem[]) => void) | undefined;
  /** What else can be done with it. */
  readonly children?: ReactNode;
}) {
  const { about, items, onPlay, heading: Heading } = props;
  const square = about.shape === "square";
  const cover = useServerPicture(about.cover, 440, square ? 440 : 660);
  const backdrop = useServerImage(about.backdrop, 1280, 720);
  const first = items === undefined ? undefined : PlayList.first(items);
  const songs = PlayList.songsToMix(items ?? []);

  function shuffle() {
    const mixed = PlayList.shuffled(songs);
    const [song] = mixed;
    if (song !== undefined) onPlay?.(song, mixed);
  }

  return (
    <HeroFrame
      backdrop={backdrop}
      cover={<Poster picture={cover} title={about.title} shape={about.shape} />}
      words={
        <>
          <div className="flex flex-wrap items-center gap-2">
            <Badge variant="secondary">{about.kind}</Badge>
            <Badge variant="outline">{props.server.name}</Badge>
          </div>
          <Heading className="text-xl font-semibold tracking-tight text-pretty wrap-anywhere lg:text-5xl lg:text-balance">
            {about.title}
          </Heading>
          {items === undefined ? null : (
            <p className="text-muted-foreground text-sm">{PlayList.summary(items)}</p>
          )}
        </>
      }
    >
      <div className="flex flex-wrap items-center gap-2">
        {onPlay === undefined || (items !== undefined && first === undefined) ? null : (
          <Button
            type="button"
            size="lg"
            className="min-h-11 flex-1 lg:min-h-0 lg:flex-none"
            disabled={first === undefined}
            onClick={() => first === undefined || onPlay(first, items)}
          >
            <Play className="fill-current" />
            {first !== undefined && Library.progress(first) !== undefined ? "Resume" : "Play"}
          </Button>
        )}
        {onPlay === undefined || songs.length === 0 ? null : (
          <Button
            type="button"
            variant="outline"
            size="lg"
            className={worded}
            title="Shuffle"
            onClick={shuffle}
          >
            <Shuffle />
            <span className={words}>Shuffle</span>
          </Button>
        )}
        {about.route === undefined ? null : <ShareButton route={about.route} />}
        {props.children}
      </div>
      {about.summary ? (
        <p className="text-muted-foreground max-w-3xl leading-6">{about.summary}</p>
      ) : null}
    </HeroFrame>
  );
}
