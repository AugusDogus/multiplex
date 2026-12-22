import { Result } from "effect";
import {
  Bookmark,
  BookmarkCheck,
  Check,
  Download,
  EyeOff,
  FileText,
  ListPlus,
  Play,
  Share2,
  Star,
  Users,
} from "lucide-react";
import { type FormEvent, useEffect, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import { Library, type MediaItem, type MetadataRole } from "../client/library";
import { type Playlist, Playlists } from "../client/playlists";
import { Watchlist } from "../client/watchlist";
import { Avatar, AvatarFallback, AvatarImage } from "../components/ui/avatar";
import { Badge } from "../components/ui/badge";
import { Button } from "../components/ui/button";
import { Input } from "../components/ui/input";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard } from "../components/v1/MediaPosterCard";
import { MediaProgressBar } from "../components/v1/MediaProgressBar";
import { cn } from "../lib/utils";
import { type Catalog, canWatchTogether, itemPosterThumb, type WatchlistState } from "./Home";
import { ListSkelly, Spinner } from "./Loading";
import { usePosterActions } from "./posterActions";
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
  const posterActions = usePosterActions();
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
  const ratingScore = item.audienceRating ?? item.rating;
  const directors = item.Director?.map((d) => d.tag).filter(Boolean) ?? [];
  const genres = item.Genre?.map((g) => g.tag).filter(Boolean) ?? [];
  const episodeCode = item.type === "episode" ? Library.episodeCode(item) : undefined;
  const summaryFacts = [
    item.year === undefined ? undefined : String(item.year),
    item.contentRating,
    runtime(item.duration),
    episodeCode && episodeCode.length > 0 ? episodeCode : undefined,
    item.studio,
  ].filter((v): v is string => v !== undefined && v.length > 0);
  const secondaryTitle =
    item.type === "episode" && item.grandparentTitle
      ? item.grandparentTitle
      : item.tagline && item.tagline.length > 0
        ? item.tagline
        : undefined;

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

          {/* Title & Rich Metadata */}
          <div className="flex min-w-0 flex-col justify-center gap-1.5 self-center lg:gap-2 lg:self-start">
            <div className="hidden flex-wrap items-center gap-2 lg:flex">
              <Badge variant="secondary" className="capitalize">
                {item.type}
              </Badge>
              {item.librarySectionTitle ? (
                <Badge variant="outline">{item.librarySectionTitle}</Badge>
              ) : null}
              <Badge variant="outline">{catalog.server.name}</Badge>
            </div>
            <h1 className="text-xl font-semibold tracking-tight text-balance sm:text-2xl lg:text-4xl lg:font-bold">
              {item.title}
            </h1>
            {secondaryTitle ? (
              <p className="text-muted-foreground text-sm sm:text-base lg:text-lg">
                {secondaryTitle}
              </p>
            ) : null}
            {directors.length > 0 ? (
              <p className="text-muted-foreground text-xs sm:text-sm">
                Directed by {directors.slice(0, 3).join(", ")}
              </p>
            ) : null}
            {summaryFacts.length > 0 ? (
              <div className="text-muted-foreground flex flex-wrap items-center gap-x-2 gap-y-1 text-xs sm:text-sm">
                {summaryFacts.map((fact, index) => (
                  <span key={`${fact}-${index}`} className="inline-flex items-center gap-2">
                    {index > 0 ? <span aria-hidden="true">·</span> : null}
                    <span>{fact}</span>
                  </span>
                ))}
              </div>
            ) : null}
            {genres.length > 0 ? (
              <>
                <p className="text-muted-foreground hidden text-sm lg:block">
                  {genres.slice(0, 5).join(" · ")}
                </p>
                <div className="scrollbar-hide -mx-1 flex gap-1.5 overflow-x-auto px-1 pb-0.5 lg:hidden">
                  {genres.slice(0, 5).map((genre) => (
                    <Badge
                      key={genre}
                      variant="secondary"
                      className="shrink-0 text-[11px] font-normal"
                    >
                      {genre}
                    </Badge>
                  ))}
                </div>
              </>
            ) : null}
            {ratingScore !== undefined ? (
              <div className="flex items-center gap-1.5 text-xs font-medium sm:text-sm">
                <Star className="fill-primary text-primary size-3.5 sm:size-4" />
                <span>{ratingScore.toFixed(1)}</span>
                <span className="text-muted-foreground">/ 10</span>
              </div>
            ) : null}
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
                <ShareButton title={item.title} />
                {posterActions && (item.Media?.length ?? 0) > 0 ? (
                  <Button
                    type="button"
                    variant="outline"
                    size="sm"
                    onClick={() => posterActions.onGetInfo(item)}
                  >
                    <FileText />
                    Get Info
                  </Button>
                ) : null}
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

      {/* v1 TechnicalDetails 3-column grid */}
      <TechnicalDetails item={item} />

      {/* Children (Seasons / Episodes / Tracks) */}
      {item.type === "show" ? (
        <Seasons client={client} catalog={catalog} show={item} {...actions} />
      ) : item.type === "season" ? (
        <Episodes client={client} server={catalog.server} season={item} {...actions} />
      ) : playable ? null : (
        <Children client={client} catalog={catalog} item={item} onSelect={props.onSelect} />
      )}

      {/* v1 Cast & Crew */}
      <CastGrid roles={item.Role} />
    </div>
  );
}

function ShareButton({ title }: { readonly title: string }) {
  const [copied, setCopied] = useState(false);
  const timerRef = useRef<number | null>(null);

  useEffect(
    () => () => {
      if (timerRef.current !== null) window.clearTimeout(timerRef.current);
    },
    [],
  );

  async function copyLink() {
    if (typeof window === "undefined" || !navigator.clipboard) return;
    try {
      await navigator.clipboard.writeText(window.location.href);
      setCopied(true);
      if (timerRef.current !== null) window.clearTimeout(timerRef.current);
      timerRef.current = window.setTimeout(() => setCopied(false), 2000);
    } catch {
      // Ignore clipboard denials.
    }
  }

  return (
    <Button
      type="button"
      variant="outline"
      size="sm"
      aria-label={`Share ${title}`}
      onClick={() => void copyLink()}
    >
      {copied ? <Check /> : <Share2 />}
      {copied ? "Link copied" : "Share"}
    </Button>
  );
}

function TechnicalDetails({ item }: { readonly item: MediaItem }) {
  const media = item.Media?.[0];
  const part = media?.Part[0];
  const streams = part?.Stream ?? [];
  const rows: { readonly label: string; readonly value: string }[] = [];

  if (media) {
    const videoParts = [
      media.videoResolution
        ? media.videoResolution.toUpperCase()
        : media.width && media.height
          ? `${media.width}×${media.height}`
          : undefined,
      media.videoCodec?.toUpperCase(),
      media.bitrate ? `${(media.bitrate / 1000).toFixed(1)} Mbps` : undefined,
    ].filter((v): v is string => Boolean(v));
    if (videoParts.length > 0) rows.push({ label: "Video", value: videoParts.join(" · ") });

    const audioParts = [
      media.audioCodec?.toUpperCase(),
      media.audioChannels
        ? media.audioChannels === 6
          ? "5.1"
          : media.audioChannels === 8
            ? "7.1"
            : `${media.audioChannels}.0`
        : undefined,
    ].filter((v): v is string => Boolean(v));
    if (audioParts.length > 0) rows.push({ label: "Audio", value: audioParts.join(" · ") });

    const containerParts = [
      media.container?.toUpperCase(),
      part?.size ? `${(part.size / (1024 * 1024 * 1024)).toFixed(2)} GB` : undefined,
    ].filter((v): v is string => Boolean(v));
    if (containerParts.length > 0)
      rows.push({ label: "Container", value: containerParts.join(" · ") });
  }

  const subtitles = Array.from(
    new Set(
      streams
        .filter((s) => s.streamType === 3)
        .map((s) => s.language ?? s.displayTitle)
        .filter((v): v is string => Boolean(v)),
    ),
  );
  if (subtitles.length > 0) {
    rows.push({ label: "Subtitles", value: subtitles.slice(0, 5).join(", ") });
  }
  if (item.studio) rows.push({ label: "Studio", value: item.studio });
  if (item.originallyAvailableAt)
    rows.push({ label: "Released", value: item.originallyAvailableAt });

  if (rows.length === 0) return null;

  return (
    <section className="bg-card grid gap-4 rounded-xl border p-4 text-sm sm:grid-cols-3">
      {rows.map((row) => (
        <div key={row.label} className="flex flex-col gap-1">
          <span className="text-muted-foreground text-xs">{row.label}</span>
          <span className="font-medium">{row.value}</span>
        </div>
      ))}
    </section>
  );
}

function CastGrid({ roles }: { readonly roles: readonly MetadataRole[] | undefined }) {
  if (!roles || roles.length === 0) return null;

  return (
    <section className="flex flex-col gap-4">
      <h2 className="text-2xl font-semibold tracking-tight">Cast &amp; Crew</h2>
      <div className="scrollbar-hide -mx-4 flex gap-4 overflow-x-auto px-4 pb-2 md:mx-0 md:px-0">
        {roles.slice(0, 18).map((person) => (
          <CastMember
            key={`${person.tag}-${person.role ?? "role"}`}
            name={person.tag}
            role={person.role}
            thumb={person.thumb}
          />
        ))}
      </div>
    </section>
  );
}

function CastMember({
  name,
  role,
  thumb,
}: {
  readonly name: string;
  readonly role?: string | undefined;
  readonly thumb?: string | undefined;
}) {
  const imageSrc = useServerImage(thumb);
  const initials = name
    .split(/\s+/)
    .filter(Boolean)
    .slice(0, 2)
    .map((part) => part[0]?.toUpperCase() ?? "")
    .join("");

  return (
    <div className="flex w-28 shrink-0 flex-col items-center gap-2.5 text-center sm:w-32">
      <Avatar className="size-20">
        {imageSrc ? <AvatarImage src={imageSrc} alt={name} /> : null}
        <AvatarFallback>{initials}</AvatarFallback>
      </Avatar>
      <div className="flex w-full flex-col gap-1">
        <p className="line-clamp-2 text-sm leading-5 font-medium">{name}</p>
        {role ? (
          <p className="text-muted-foreground line-clamp-2 text-xs leading-4">{role}</p>
        ) : null}
      </div>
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
  const [hasProgress, setHasProgress] = useState(() => Library.hasWatchProgress(item));
  const [state, setState] = useState<
    | { readonly kind: "Idle" }
    | { readonly kind: "Saving"; readonly target: boolean }
    | { readonly kind: "Failed"; readonly message: string }
  >({ kind: "Idle" });
  async function set(target: boolean) {
    setState({ kind: "Saving", target });
    const result = await runResult(
      target ? client.scrobble(server, item.ratingKey) : client.unscrobble(server, item.ratingKey),
    );
    if (Result.isFailure(result))
      return setState({ kind: "Failed", message: describe(result.failure) });
    setWatched(target);
    setHasProgress(target);
    setState({ kind: "Idle" });
    props.onChanged();
  }
  const showMarkWatched = !watched;
  const showMarkUnwatched = watched || hasProgress;
  return (
    <>
      {showMarkWatched ? (
        <Button
          type="button"
          variant="outline"
          size="sm"
          disabled={state.kind === "Saving"}
          loading={state.kind === "Saving" && state.target}
          onClick={() => void set(true)}
        >
          <Check />
          Mark Watched
        </Button>
      ) : null}
      {showMarkUnwatched ? (
        <Button
          type="button"
          variant="outline"
          size="sm"
          disabled={state.kind === "Saving"}
          loading={state.kind === "Saving" && !state.target}
          onClick={() => void set(false)}
        >
          <EyeOff />
          Mark Unwatched
        </Button>
      ) : null}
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
