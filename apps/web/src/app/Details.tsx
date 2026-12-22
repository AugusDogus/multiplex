import { Result } from "effect";
import {
  Bookmark,
  BookmarkCheck,
  Check,
  Download,
  EyeOff,
  ListPlus,
  Play,
  Users,
} from "lucide-react";
import { type FormEvent, useEffect, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { type Playlist, Playlists } from "../client/playlists";
import { Watchlist } from "../client/watchlist";
import { Badge } from "../components/ui/badge";
import { Button } from "../components/ui/button";
import { Input } from "../components/ui/input";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard } from "../components/v1/MediaPosterCard";
import { MediaProgressBar } from "../components/v1/MediaProgressBar";
import { cn } from "../lib/utils";
import { type Catalog, canWatchTogether, itemPosterThumb, type WatchlistState } from "./Home";
import { ListSkelly, Spinner } from "./Loading";
import { describe, runResult } from "./run";
import { useServerImage } from "./serverImages";

type Load<A> =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
  | { readonly kind: "Loaded"; readonly value: A };

function useChildren(client: WebClient, server: VerifiedServer, ratingKey: string) {
  const [state, setState] = useState<Load<readonly MediaItem[]>>({ kind: "Loading" });
  useEffect(() => {
    let cancelled = false;
    setState({ kind: "Loading" });
    runResult(client.children(server, ratingKey)).then((result) => {
      if (cancelled) return;
      setState(
        Result.isSuccess(result)
          ? { kind: "Loaded", value: result.success }
          : { kind: "Failed", message: describe(result.failure) },
      );
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, ratingKey]);
  return state;
}

const runtime = (ms: number | undefined) => (ms === undefined ? undefined : Format.duration(ms));

type Actions = {
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
};

/** Full-page v1 MediaItemDetails layout: DetailsHero, technical badges, playlists, seasons/episodes. */
export function Details(
  props: Actions & {
    readonly client: WebClient;
    readonly catalog: Catalog;
    readonly item: MediaItem;
    readonly watchlist: WatchlistState;
    readonly onChanged: () => void;
    readonly onSetWatchlist: (item: MediaItem, on: boolean) => Promise<boolean>;
    readonly onRemoveFromContinueWatching: (item: MediaItem) => Promise<boolean>;
  },
) {
  const { client, catalog, item } = props;
  const actions: Actions = {
    onSelect: props.onSelect,
    onPlay: props.onPlay,
    onWatchTogether: props.onWatchTogether,
  };
  const playable = Library.isPlayable(item);
  const backdropSrc = useServerImage(item.grandparentArt ?? item.art ?? item.thumb);
  const posterSrc = useServerImage(itemPosterThumb(item));
  const remaining =
    item.viewOffset && item.duration && item.viewOffset < item.duration
      ? Format.remainingTime(item.duration, item.viewOffset)
      : undefined;
  const media = item.Media?.[0];

  return (
    <div className="mx-auto flex w-full max-w-6xl min-w-0 flex-1 flex-col gap-8 px-4 py-6 pb-24 md:px-8 lg:pb-12">
      {/* v1 DetailsHero: edge-to-edge compact grid on mobile, lush inset hero card on desktop */}
      <section className="lg:bg-card relative -mx-4 -mt-6 overflow-hidden md:-mx-8 lg:mx-0 lg:mt-0 lg:rounded-2xl lg:border lg:shadow-lg">
        {backdropSrc ? (
          <div className="pointer-events-none absolute inset-0 overflow-hidden">
            <img
              src={backdropSrc}
              alt=""
              className="size-full scale-105 object-cover opacity-30 blur-md lg:opacity-25 lg:blur-xl"
              decoding="async"
            />
            <div className="from-background via-background/95 to-background/65 lg:via-background/85 lg:to-background/60 absolute inset-0 bg-linear-to-t" />
          </div>
        ) : null}

        <div className="relative grid grid-cols-[108px_minmax(0,1fr)] items-center gap-x-4 gap-y-4 px-4 py-5 md:px-8 lg:grid-cols-[210px_minmax(0,1fr)] lg:items-start lg:gap-x-8 lg:gap-y-5 lg:p-8">
          {/* Poster */}
          <div className="flex flex-col gap-2 self-start lg:row-span-2">
            <div className="bg-muted ring-border relative aspect-2/3 w-full overflow-hidden rounded-lg shadow-2xl ring-1 lg:rounded-xl">
              {posterSrc ? (
                <img
                  src={posterSrc}
                  alt={item.title}
                  className="size-full rounded-[inherit] object-cover"
                  decoding="async"
                />
              ) : (
                <div className="flex size-full items-center justify-center">
                  <Play className="text-muted-foreground size-10 lg:size-12" />
                </div>
              )}
              {Library.progress(item) !== undefined ? (
                <MediaProgressBar
                  value={(Library.progress(item) ?? 0) * 100}
                  className="absolute right-0 bottom-0 left-0 h-1.5 bg-black/40"
                  fillClassName="bg-primary"
                />
              ) : null}
            </div>
            {remaining ? (
              <div className="bg-primary text-primary-foreground lg:bg-muted lg:text-foreground rounded-md px-2 py-1.5 text-center text-xs font-semibold shadow-sm lg:px-3 lg:py-2 lg:text-sm lg:font-medium">
                {remaining}
              </div>
            ) : null}
          </div>

          {/* Title & Metadata */}
          <div className="flex min-w-0 flex-col justify-center gap-1.5 self-center lg:self-start">
            {item.grandparentTitle ? (
              <p className="text-muted-foreground text-xs font-medium lg:text-sm">
                {item.grandparentTitle}
                {Library.episodeCode(item) ? ` · ${Library.episodeCode(item)}` : ""}
              </p>
            ) : null}
            <h1 className="text-xl font-semibold tracking-tight text-balance sm:text-2xl lg:text-4xl lg:font-bold">
              {item.title}
            </h1>
            <div className="text-muted-foreground mt-0.5 flex flex-wrap items-center gap-1.5 text-xs lg:mt-1 lg:gap-2 lg:text-sm">
              {item.year !== undefined ? <Badge variant="secondary">{item.year}</Badge> : null}
              {runtime(item.duration) ? (
                <Badge variant="secondary">{runtime(item.duration)}</Badge>
              ) : null}
              <Badge variant="outline" className="capitalize">
                {item.type}
              </Badge>
            </div>
          </div>

          {/* Actions & Summary */}
          <div className="col-span-2 flex min-w-0 flex-col gap-4 lg:col-span-1">
            <div className="flex flex-col gap-2.5 pt-0.5 lg:order-2 lg:pt-1">
              {playable || canWatchTogether(item) ? (
                <div className="flex flex-wrap items-center gap-2 lg:gap-2.5">
                  {playable ? (
                    <Button
                      type="button"
                      size="lg"
                      className="min-h-11 flex-1 sm:flex-none"
                      onClick={() => props.onPlay(item)}
                    >
                      <Play className="fill-current" />
                      {item.viewOffset ? "Resume" : "Play"}
                    </Button>
                  ) : null}
                  {canWatchTogether(item) ? (
                    <Button
                      type="button"
                      variant="secondary"
                      size="lg"
                      className="min-h-11 flex-1 sm:flex-none"
                      onClick={() => props.onWatchTogether(item)}
                    >
                      <Users />
                      Watch Together
                    </Button>
                  ) : null}
                </div>
              ) : null}
              <div className="flex flex-wrap items-center gap-2">
                {Library.canMarkWatched(item) ? (
                  <WatchedToggle
                    client={client}
                    server={catalog.server}
                    item={item}
                    onChanged={props.onChanged}
                  />
                ) : null}
                <WatchlistToggle
                  watchlist={props.watchlist}
                  item={item}
                  onSet={props.onSetWatchlist}
                />
                <RemoveFromContinueWatching
                  item={item}
                  listed={catalog.continueWatching.some((i) => i.ratingKey === item.ratingKey)}
                  onRemove={props.onRemoveFromContinueWatching}
                />
                <DownloadButton client={client} server={catalog.server} item={item} />
              </div>
            </div>

            {item.summary ? (
              <p className="text-muted-foreground max-w-3xl text-sm leading-6 text-pretty lg:order-1 lg:text-base">
                {item.summary}
              </p>
            ) : null}

            <div className="lg:order-3">
              <AddToPlaylist client={client} server={catalog.server} item={item} />
            </div>
          </div>
        </div>
      </section>

      {/* v1 TechnicalDetails */}
      {media ? (
        <section className="bg-card/60 flex flex-wrap items-center gap-2 rounded-xl border px-4 py-3 text-xs">
          <span className="text-muted-foreground mr-2 font-medium">Technical</span>
          {media.width && media.height ? (
            <Badge variant="outline">
              {media.width}×{media.height}
            </Badge>
          ) : null}
          {media.videoCodec ? (
            <Badge variant="outline" className="uppercase">
              {media.videoCodec}
            </Badge>
          ) : null}
          {media.audioCodec ? (
            <Badge variant="outline" className="uppercase">
              {media.audioCodec}
            </Badge>
          ) : null}
          {media.container ? (
            <Badge variant="outline" className="uppercase">
              {media.container}
            </Badge>
          ) : null}
          {media.bitrate ? (
            <Badge variant="outline">{Math.round(media.bitrate / 1000)} Mbps</Badge>
          ) : null}
        </section>
      ) : null}

      {/* Children (Seasons / Episodes / Tracks) */}
      {item.type === "show" ? (
        <Seasons client={client} catalog={catalog} show={item} {...actions} />
      ) : item.type === "season" ? (
        <Episodes client={client} server={catalog.server} season={item} {...actions} />
      ) : playable ? null : (
        <Children client={client} catalog={catalog} item={item} onSelect={props.onSelect} />
      )}
    </div>
  );
}

type Saving =
  | { readonly kind: "Idle" }
  | { readonly kind: "Downloading" }
  | { readonly kind: "Failed"; readonly message: string };

const releaseDownloadMs = 60_000;

function DownloadButton(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly item: MediaItem;
}) {
  const { client, server, item } = props;
  const [state, setState] = useState<Saving>({ kind: "Idle" });
  if (Result.isFailure(Library.downloadUrl(server, item))) return null;
  async function save() {
    setState({ kind: "Downloading" });
    const result = await runResult(client.download(server, item));
    if (Result.isFailure(result))
      return setState({
        kind: "Failed",
        message: `${describe(result.failure)} Nothing was saved; try Download again.`,
      });
    const href = URL.createObjectURL(result.success.blob);
    const link = document.createElement("a");
    link.href = href;
    link.download = result.success.filename;
    link.rel = "noopener";
    document.body.append(link);
    link.click();
    link.remove();
    setTimeout(() => URL.revokeObjectURL(href), releaseDownloadMs);
    setState({ kind: "Idle" });
  }
  return (
    <>
      <Button
        type="button"
        variant="outline"
        size="sm"
        aria-label={`Download ${item.title}`}
        loading={state.kind === "Downloading"}
        onClick={save}
      >
        <Download />
        Download
      </Button>
      {state.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          {state.message}
        </p>
      ) : null}
    </>
  );
}

function WatchedToggle(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly item: MediaItem;
  readonly onChanged: () => void;
}) {
  const { client, server, item } = props;
  const [watched, setWatched] = useState(() => Library.isWatched(item));
  const [state, setState] = useState<
    | { readonly kind: "Idle" }
    | { readonly kind: "Saving" }
    | { readonly kind: "Failed"; readonly message: string }
  >({ kind: "Idle" });
  async function toggle() {
    setState({ kind: "Saving" });
    const result = await runResult(
      watched ? client.unscrobble(server, item.ratingKey) : client.scrobble(server, item.ratingKey),
    );
    if (Result.isFailure(result))
      return setState({ kind: "Failed", message: describe(result.failure) });
    setWatched(!watched);
    setState({ kind: "Idle" });
    props.onChanged();
  }
  return (
    <>
      <Button
        type="button"
        variant="outline"
        size="sm"
        aria-pressed={watched}
        loading={state.kind === "Saving"}
        onClick={toggle}
      >
        <Check />
        {watched ? "Mark Unwatched" : "Mark Watched"}
      </Button>
      {state.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          {state.message}
        </p>
      ) : null}
    </>
  );
}

function RemoveFromContinueWatching(props: {
  readonly item: MediaItem;
  readonly listed: boolean;
  readonly onRemove: (item: MediaItem) => Promise<boolean>;
}) {
  const [saving, setSaving] = useState(false);
  if (!props.listed && props.item.viewOffset === undefined) return null;
  async function remove() {
    setSaving(true);
    await props.onRemove(props.item);
    setSaving(false);
  }
  return (
    <Button type="button" variant="outline" size="sm" loading={saving} onClick={remove}>
      <EyeOff />
      Remove from Continue Watching
    </Button>
  );
}

function WatchlistToggle(props: {
  readonly watchlist: WatchlistState;
  readonly item: MediaItem;
  readonly onSet: (item: MediaItem, on: boolean) => Promise<boolean>;
}) {
  const [saving, setSaving] = useState(false);
  const discoverKey = Watchlist.keyOf(props.item);
  if (
    props.watchlist.kind !== "Known" ||
    discoverKey === undefined ||
    props.item.type === "episode"
  )
    return null;
  const listed = Watchlist.has(props.watchlist.entries, discoverKey);
  async function toggle() {
    setSaving(true);
    await props.onSet(props.item, !listed);
    setSaving(false);
  }
  return (
    <Button
      type="button"
      variant="outline"
      size="sm"
      aria-pressed={listed}
      loading={saving}
      onClick={toggle}
    >
      {listed ? <BookmarkCheck /> : <Bookmark />}
      {listed ? "Remove from Watchlist" : "Add to Watchlist"}
    </Button>
  );
}

function AddToPlaylist(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly item: MediaItem;
}) {
  const { client, server, item } = props;
  const [playlists, setPlaylists] = useState<Load<readonly Playlist[]>>({ kind: "Loading" });
  const [open, setOpen] = useState(false);

  useEffect(() => {
    if (!open || Playlists.typeOf(item) === undefined) return;
    let cancelled = false;
    setPlaylists({ kind: "Loading" });
    runResult(client.playlists(server)).then((result) => {
      if (cancelled) return;
      setPlaylists(
        Result.isSuccess(result)
          ? { kind: "Loaded", value: result.success }
          : { kind: "Failed", message: describe(result.failure) },
      );
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, item, open]);

  if (Playlists.typeOf(item) === undefined) return null;

  if (!open) {
    return (
      <div>
        <Button type="button" variant="ghost" size="sm" onClick={() => setOpen(true)}>
          <ListPlus />
          Add to playlist
        </Button>
      </div>
    );
  }

  if (playlists.kind === "Loading") {
    return (
      <div className="flex items-center gap-2 pt-1">
        <Spinner label="Loading playlists" />
      </div>
    );
  }
  if (playlists.kind === "Failed") {
    return (
      <p className="text-destructive text-sm" role="alert">
        {playlists.message}
      </p>
    );
  }

  return (
    <PlaylistForm
      client={client}
      server={server}
      item={item}
      playlists={playlists.value}
      onCreated={(created) =>
        setPlaylists((now) =>
          now.kind === "Loaded" ? { kind: "Loaded", value: [...now.value, created] } : now,
        )
      }
    />
  );
}

const newPlaylist = "new";

type Adding =
  | { readonly kind: "Idle" }
  | { readonly kind: "Saving" }
  | { readonly kind: "Added"; readonly title: string }
  | { readonly kind: "Failed"; readonly message: string };

export function PlaylistForm(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly item: MediaItem;
  readonly playlists: readonly Playlist[];
  readonly onCreated: (playlist: Playlist) => void;
}) {
  const { client, server, item } = props;
  const [choice, setChoice] = useState<string | undefined>(undefined);
  const [title, setTitle] = useState("");
  const [state, setState] = useState<Adding>({ kind: "Idle" });
  const accepting = Playlists.accepting(props.playlists, item);
  const selected = choice ?? accepting[0]?.ratingKey ?? newPlaylist;
  const target = accepting.find((p) => p.ratingKey === selected);
  const name = title.trim();

  async function submit(event: FormEvent) {
    event.preventDefault();
    if (target === undefined && name === "") return;
    setState({ kind: "Saving" });
    if (target !== undefined) {
      const result = await runResult(client.addToPlaylist(server, target, item));
      return setState(
        Result.isSuccess(result)
          ? { kind: "Added", title: target.title }
          : { kind: "Failed", message: describe(result.failure) },
      );
    }
    const result = await runResult(client.createPlaylist(server, name, item));
    if (Result.isFailure(result))
      return setState({ kind: "Failed", message: describe(result.failure) });
    const created = result.success;
    props.onCreated(created);
    setChoice(created.ratingKey);
    setTitle("");
    setState({ kind: "Added", title: created.title });
  }

  return (
    <div className="flex flex-col gap-2 pt-1">
      <form
        className="flex flex-wrap items-center gap-2"
        aria-label={`Add ${item.title} to a playlist`}
        onSubmit={submit}
      >
        <label className="sr-only" htmlFor="playlist-select">
          Playlist
        </label>
        <select
          id="playlist-select"
          className="border-input bg-background text-foreground focus-visible:ring-ring h-9 rounded-lg border px-3 text-sm outline-none focus-visible:ring-2"
          value={selected}
          onChange={(e) => {
            setChoice(e.target.value);
            setState({ kind: "Idle" });
          }}
        >
          {accepting.map((p) => (
            <option key={p.ratingKey} value={p.ratingKey}>
              {p.title}
            </option>
          ))}
          <option value={newPlaylist}>New playlist</option>
        </select>
        {target === undefined ? (
          <Input
            aria-label="New playlist name"
            placeholder="New playlist name"
            value={title}
            onChange={(e) => setTitle(e.target.value)}
            className="w-52"
          />
        ) : null}
        <Button
          type="submit"
          variant="secondary"
          loading={state.kind === "Saving"}
          disabled={target === undefined && name === ""}
        >
          Add to playlist
        </Button>
      </form>
      {state.kind === "Added" ? (
        <p className="text-muted-foreground text-xs" role="status">
          Added to {state.title}.
        </p>
      ) : null}
      {state.kind === "Failed" ? (
        <p className="text-destructive text-xs" role="alert">
          {state.message} {item.title} was not added; try again.
        </p>
      ) : null}
    </div>
  );
}

function Children(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly item: MediaItem;
  readonly onSelect: (item: MediaItem) => void;
}) {
  const { catalog } = props;
  const children = useChildren(props.client, catalog.server, props.item.ratingKey);
  if (children.kind === "Loading")
    return <ListSkelly name="multiplex-details-items" count={3} label="Loading items" />;
  if (children.kind === "Failed")
    return (
      <p className="text-destructive text-sm" role="alert">
        {children.message}
      </p>
    );
  return (
    <MediaCarousel
      className="-mx-4 md:-mx-8"
      header={
        <h2 className="text-xl font-semibold tracking-tight">
          {Format.itemCount(children.value.length)}
        </h2>
      }
    >
      {children.value.map((child) => (
        <MediaPosterCard
          key={child.ratingKey}
          title={child.title}
          subtitle={child.year === undefined ? undefined : String(child.year)}
          thumb={itemPosterThumb(child)}
          shape={child.type === "album" || child.type === "track" ? "square" : "poster"}
          onOpen={() => props.onSelect(child)}
        />
      ))}
    </MediaCarousel>
  );
}

/** The season to open first: the earliest one with something left to watch. */
export function defaultSeason(seasons: readonly MediaItem[]) {
  return seasons.find((s) => !Library.isWatched(s) && s.index !== 0) ?? seasons[0];
}

function Seasons(
  props: Actions & {
    readonly client: WebClient;
    readonly catalog: Catalog;
    readonly show: MediaItem;
  },
) {
  const { client, catalog } = props;
  const children = useChildren(client, catalog.server, props.show.ratingKey);
  const [chosen, setChosen] = useState<string | undefined>(undefined);
  if (children.kind === "Loading")
    return <ListSkelly name="multiplex-details-seasons" count={3} label="Loading seasons" />;
  if (children.kind === "Failed")
    return (
      <p className="text-destructive text-sm" role="alert">
        {children.message}
      </p>
    );
  const seasons = children.value;
  if (seasons.length === 0) return null;
  const selected = seasons.find((s) => s.ratingKey === chosen) ?? defaultSeason(seasons);
  if (!selected) return null;

  return (
    <section className="flex flex-col gap-5">
      <div className="flex flex-wrap items-center gap-2" role="tablist" aria-label="Seasons">
        {seasons.map((season) => {
          const active = season.ratingKey === selected.ratingKey;
          return (
            <button
              key={season.ratingKey}
              type="button"
              role="tab"
              aria-selected={active}
              onClick={() => setChosen(season.ratingKey)}
              className={cn(
                "cursor-pointer rounded-full px-4 py-1.5 text-sm font-medium transition-colors",
                active
                  ? "bg-primary text-primary-foreground"
                  : "bg-secondary text-secondary-foreground hover:bg-accent",
              )}
            >
              {season.title}
            </button>
          );
        })}
      </div>
      <Episodes
        client={client}
        server={catalog.server}
        season={selected}
        onSelect={props.onSelect}
        onPlay={props.onPlay}
        onWatchTogether={props.onWatchTogether}
      />
    </section>
  );
}

function Episodes(
  props: Actions & {
    readonly client: WebClient;
    readonly server: VerifiedServer;
    readonly season: MediaItem;
  },
) {
  const children = useChildren(props.client, props.server, props.season.ratingKey);
  if (children.kind === "Loading")
    return <ListSkelly name="multiplex-details-episodes" count={4} label="Loading episodes" />;
  if (children.kind === "Failed")
    return (
      <p className="text-destructive text-sm" role="alert">
        {children.message}
      </p>
    );
  if (children.value.length === 0) {
    return <p className="text-muted-foreground text-sm">No episodes in this season.</p>;
  }

  return (
    <div className="grid grid-cols-1 gap-5 sm:grid-cols-2 lg:grid-cols-3">
      {children.value.map((episode) => (
        <EpisodeCard
          key={episode.ratingKey}
          episode={episode}
          onSelect={props.onSelect}
          onPlay={props.onPlay}
          onWatchTogether={props.onWatchTogether}
        />
      ))}
    </div>
  );
}

function EpisodeCard({
  episode,
  onSelect,
  onPlay,
  onWatchTogether,
}: {
  readonly episode: MediaItem;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
}) {
  const thumb = useServerImage(episode.thumb ?? episode.art);
  const progress = Library.progress(episode);
  const code = Library.episodeCode(episode);
  const dur = runtime(episode.duration);

  return (
    <article className="group flex min-w-0 flex-col gap-3">
      <div className="bg-muted relative aspect-video overflow-hidden rounded-xl shadow-lg">
        <button
          type="button"
          onClick={() => onSelect(episode)}
          aria-label={`View details for ${episode.title}`}
          className="block size-full cursor-pointer text-left"
        >
          {thumb ? (
            <img
              src={thumb}
              alt={`${episode.title} thumbnail`}
              className="size-full rounded-[inherit] object-cover transition-transform duration-200 group-hover:scale-105"
              decoding="async"
            />
          ) : (
            <div className="flex size-full items-center justify-center">
              <Play className="text-muted-foreground size-10" />
            </div>
          )}
          <div className="pointer-events-none absolute inset-0 bg-linear-to-t from-black/60 via-transparent to-transparent opacity-80" />
          {progress !== undefined && progress > 0 ? (
            <MediaProgressBar
              value={progress * 100}
              className="absolute right-0 bottom-0 left-0 h-1 bg-black/40"
              fillClassName="bg-primary"
            />
          ) : null}
        </button>

        {Library.isPlayable(episode) ? (
          <Button
            type="button"
            size="icon"
            className="absolute top-1/2 left-1/2 size-12 -translate-x-1/2 -translate-y-1/2 rounded-full opacity-0 transition-opacity group-hover:opacity-100"
            onClick={() => onPlay(episode)}
            aria-label={`Play ${episode.title}`}
          >
            <Play className="fill-current" />
          </Button>
        ) : null}
      </div>

      <div className="flex min-w-0 flex-col gap-1">
        <div className="flex items-start justify-between gap-2">
          <button
            type="button"
            onClick={() => onSelect(episode)}
            className="focus-visible:ring-ring min-w-0 cursor-pointer rounded-sm text-left focus-visible:ring-2 focus-visible:outline-none"
          >
            <h3 className="line-clamp-2 text-sm leading-5 font-medium">{episode.title}</h3>
          </button>
          {canWatchTogether(episode) ? (
            <Button
              type="button"
              variant="ghost"
              size="icon-xs"
              aria-label={`Watch Together ${episode.title}`}
              onClick={() => onWatchTogether(episode)}
            >
              <Users className="size-3.5" />
            </Button>
          ) : null}
        </div>
        <p className="text-muted-foreground text-xs">{[code, dur].filter(Boolean).join(" · ")}</p>
        {episode.summary ? (
          <p className="text-muted-foreground line-clamp-2 text-xs leading-5">{episode.summary}</p>
        ) : null}
      </div>
    </article>
  );
}
