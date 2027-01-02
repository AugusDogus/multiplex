import { Result } from "effect";
import {
  Bookmark,
  BookmarkCheck,
  Check,
  Download,
  EyeOff,
  FileText,
  ListEnd,
  ListPlus,
  ListStart,
  MoreHorizontal,
  Play,
  Star,
  Trash2,
  Users,
} from "lucide-react";
import { type ReactNode, useEffect, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import { Facts } from "../client/facts";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import { Library, type MediaItem, type MetadataRole } from "../client/library";
import { Playlists } from "../client/playlists";
import { Cast } from "../client/cast";
import { PlayList } from "../client/playList";
import { Watchlist } from "../client/watchlist";
import { Badge } from "../components/ui/badge";
import { Button } from "../components/ui/button";
import { Menu, MenuItem, MenuPopup, MenuTrigger } from "../components/ui/menu";
import { Skeleton } from "../components/ui/skeleton";
import { Spinner as ButtonSpinner } from "../components/ui/spinner";
import { MediaCarousel } from "../components/v1/MediaCarousel";
import { MediaPosterCard } from "../components/v1/MediaPosterCard";
import { MediaProgressBar } from "../components/v1/MediaProgressBar";
import { cn } from "../lib/utils";
import { type Catalog, canWatchTogether, ItemTile, type WatchlistState } from "./Home";
import { useDownload } from "./download";
import { ActionProblem, heroButton, HeroFrame, Poster, worded, words } from "./Hero";
import { InAppLink } from "./inAppLink";
import { heroPictures, itemPosterThumb, posterSize } from "./itemPictures";
import { type Loaded, useKept } from "./kept";
import { BelowSkelly, ChildrenSkelly } from "./pageSkeletons";
import { PersonFace } from "./PersonPage";
import { useNearViewport } from "./nearViewport";
import { firstToWatch, nextEpisode, resumeEpisode } from "./nextEpisode";
import { gridClass, shelfPosterWidth } from "./gridClass";
import { usePosterActions } from "./posterActions";
import { preloadEngine } from "./preloadEngine";
import { Route } from "./router";
import { runResult } from "./run";
import { Problem } from "../client/problem";
import { LoadFailed, ProblemCard } from "../components/ui/problem";
import { Picture, useServerHref, useServerImage, useServerPicture } from "./serverImages";
import { ShareButton } from "./ShareButton";
import { isMusic, songLine } from "./songs";
import { TrackList } from "./TrackList";
import { useRest } from "./useRest";
import { listsChildren, usePageCache, useWarm } from "./warm";

function useChildren(client: WebClient, server: VerifiedServer, item: MediaItem) {
  const { ratingKey } = item;
  return useKept(usePageCache().children, listsChildren(item) ? ratingKey : undefined, () =>
    client.children(server, ratingKey),
  );
}

/**
 * The whole item. Rows and grids carry a short copy without cast, director or streams, so the
 * page draws that at once and fills in the rest from the item's own metadata, unless it has been
 * read before. If that fails the short copy stays and the reason is shown.
 */
function useFullItem(client: WebClient, server: VerifiedServer, item: MediaItem) {
  const { ratingKey } = item;
  const { state } = useKept(usePageCache().details, ratingKey, () =>
    client.details(server, ratingKey),
  );
  // Read before, it is all here: that it could not be read again leaves nothing out.
  return state.kind === "Loaded"
    ? { item: state.value, isWhole: true, error: null }
    : { item, isWhole: false, error: state.kind === "Failed" ? state.problem : null };
}

type Actions = {
  readonly onSelect: (item: MediaItem) => void;
  /** Opens a page known only by its key, such as an episode's show. */
  readonly onOpenKey: (ratingKey: string) => void;
  /** Plays an item, and after a song the ones that follow it in `list`. */
  readonly onPlay: (item: MediaItem, list?: readonly MediaItem[]) => void;
  readonly onWatchTogether: (item: MediaItem) => void;
};

/** v1's item page: hero, technical strip, seasons or episodes, cast. */
export function Details(
  props: Actions & {
    readonly client: WebClient;
    readonly catalog: Catalog;
    readonly item: MediaItem;
    readonly watchlist: WatchlistState;
    readonly onOpenPerson: (person: Extract<Route, { readonly kind: "Person" }>) => void;
    /** It was marked, and the server has taken it. */
    readonly onMarked: (item: MediaItem, watched: boolean) => void;
    /** The whole item arrived, with the library and parents a row may not name. */
    readonly onLoaded?: ((item: MediaItem) => void) | undefined;
    readonly onSetWatchlist: (item: MediaItem, on: boolean) => Promise<boolean>;
    readonly onRemoveFromContinueWatching: (item: MediaItem) => Promise<boolean>;
  },
) {
  const { client, catalog } = props;
  const { server } = catalog;
  const { item, isWhole, error } = useFullItem(client, server, props.item);
  const { state: children } = useChildren(client, server, item);
  const { onLoaded } = props;
  useEffect(() => onLoaded?.(item), [onLoaded, item]);
  // Play is the likely next step.
  useEffect(() => preloadEngine(props.item.type), [props.item.type]);

  return (
    <div className="flex min-w-0 flex-1 flex-col gap-6 px-4 pb-24 md:px-8 lg:gap-8 lg:pt-4 lg:pb-8">
      <Hero {...props} item={item} isWhole={isWhole} episodes={children} />
      {error === null ? null : (
        <ProblemCard
          problem={{ ...error, text: `Some details could not be loaded. ${error.text}` }}
          className="pr-4"
        />
      )}
      {item.summary ? <Synopsis summary={item.summary} /> : null}
      <TechnicalStrip item={item} />
      {listsChildren(item) ? (
        <ItemChildren
          client={client}
          catalog={catalog}
          item={item}
          children={children}
          onSelect={props.onSelect}
          onPlay={props.onPlay}
        />
      ) : null}
      <CastGrid roles={item.Role} onOpen={props.onOpenPerson} />
      {/* Last, so that the cast stays where it is when this goes. */}
      {listsChildren(item) && children.kind === "Loading" ? (
        <BelowSkelly of={item} label="Loading the rest of this page" />
      ) : null}
    </div>
  );
}

type DetailsProps = Parameters<typeof Details>[0];
type HeroProps = DetailsProps & {
  /** Not only the short copy that a row or a grid carries. */
  readonly isWhole: boolean;
  readonly episodes: Loaded<readonly MediaItem[]>;
};

function Hero(props: HeroProps) {
  const { catalog, item } = props;
  const hrefOf = useServerHref();
  const pictures = heroPictures(item);
  const backdrop = useServerImage(
    pictures.backdrop.path,
    pictures.backdrop.width,
    pictures.backdrop.height,
  );
  const music = isMusic(item);
  const large = useServerPicture(
    pictures.poster.path,
    pictures.poster.width,
    pictures.poster.height,
  );
  // Until it comes, the one on the card that was pressed. Off: it is not worth loading for this.
  const small = useServerPicture(itemPosterThumb(item), posterSize.width, posterSize.height, false);
  const poster = large.kind === "Loading" ? small : large;
  const resumeMs = Library.resumeMs(item);
  const remaining =
    resumeMs > 0 && item.duration && resumeMs < item.duration
      ? Format.remainingTime(item.duration, resumeMs)
      : undefined;
  const { title, subtitle = music ? songLine(item) || undefined : undefined } = Facts.titles(item);
  const directors = Facts.directors(item);
  // A short copy of a film may leave them out. Their line is there from the start, so that Play
  // does not move away from under the pointer, and stays even if nobody is named after all.
  const [awaitsDirectors] = useState(
    !props.isWhole && !directors && ["movie", "episode"].includes(item.type),
  );
  // Of a show or a season hardly any server names them. One that does has them there next time.
  const [namesDirectors] = useState(props.isWhole || directors !== undefined || awaitsDirectors);
  const facts = Facts.summary(item);
  const genres = item.Genre?.map((g) => g.tag) ?? [];
  const rating = Facts.rating(item);
  const code = Library.episodeCode(item);
  /** The show that heads the page of its season or episode, and has one of its own. */
  const show =
    item.type === "season"
      ? item.parentRatingKey
      : item.type === "episode"
        ? item.grandparentRatingKey
        : undefined;
  const season = item.parentRatingKey;

  return (
    <HeroFrame
      backdrop={backdrop}
      cover={
        <>
          <Poster
            picture={poster}
            title={item.title}
            shape={
              music
                ? "square"
                : item.type === "photoalbum"
                  ? "photo"
                  : item.type === "clip"
                    ? "wide"
                    : "poster"
            }
          />
          {remaining ? (
            <div className="bg-primary text-primary-foreground lg:bg-muted lg:text-foreground rounded-md px-2 py-1.5 text-center text-xs font-semibold shadow-sm lg:px-3 lg:py-2 lg:text-sm lg:font-medium lg:shadow-none">
              {remaining}
            </div>
          ) : null}
        </>
      }
      words={
        <>
          <div className="hidden flex-wrap items-center gap-2 lg:flex">
            <Badge variant="secondary">{Facts.typeLabel(item.type)}</Badge>
            {item.librarySectionTitle ? (
              <Badge variant="outline">{item.librarySectionTitle}</Badge>
            ) : null}
            <Badge variant="outline">{catalog.server.name}</Badge>
          </div>
          <h1 className="text-xl font-semibold tracking-tight text-pretty wrap-anywhere lg:text-6xl lg:text-balance">
            {show === undefined ? (
              title
            ) : (
              <a
                href={hrefOf({ kind: "Item", ratingKey: show })}
                onClick={(event) => InAppLink.follow(event, () => props.onOpenKey(show))}
                className="hover:underline"
              >
                {title}
              </a>
            )}
          </h1>
          {subtitle ? (
            <p className="text-foreground/75 lg:text-muted-foreground text-base lg:text-2xl">
              {subtitle}
            </p>
          ) : null}
          {directors && namesDirectors ? (
            <p className="text-muted-foreground">Directed by {directors}</p>
          ) : awaitsDirectors ? (
            <div className="flex h-6 items-center">
              {props.isWhole ? null : <Skeleton className="h-4 w-44" />}
            </div>
          ) : null}
          {facts.length > 0 || code !== undefined ? (
            <div className="text-muted-foreground flex flex-wrap items-center gap-2 text-sm">
              {facts.map((fact) => (
                <span key={fact}>{fact}</span>
              ))}
              {code === undefined ? null : season === undefined ? (
                <span>{code}</span>
              ) : (
                <a
                  href={hrefOf({ kind: "Item", ratingKey: season })}
                  onClick={(event) => InAppLink.follow(event, () => props.onOpenKey(season))}
                  className="hover:text-foreground hover:underline"
                >
                  {code}
                </a>
              )}
            </div>
          ) : null}
          {genres.length > 0 ? (
            <>
              <p className="text-muted-foreground hidden text-sm lg:block">
                {Facts.genres(genres)}
              </p>
              <div className="scrollbar-hide -mx-1 flex gap-2.5 overflow-x-auto px-1 pb-0.5 lg:hidden">
                {genres.map((genre) => (
                  <Badge key={genre} variant="secondary" className="shrink-0 text-xs font-normal">
                    {genre}
                  </Badge>
                ))}
              </div>
            </>
          ) : null}
          {rating ? (
            <div className="flex items-center gap-2 text-sm">
              <Star className="fill-primary text-primary size-4" aria-hidden="true" />
              <span>
                <span className="sr-only">Rated </span>
                {rating}
              </span>
            </div>
          ) : null}
        </>
      }
    >
      <HeroActions {...props} />
      {item.summary ? (
        <p className="text-foreground/85 hidden max-w-xl leading-6 text-pretty lg:block">
          {item.summary}
        </p>
      ) : null}
    </HeroFrame>
  );
}

/** Applies to an item in the Continue Watching row, or one with its own resume point. */
export function canRemoveFromContinueWatching(
  item: MediaItem,
  continueWatching: readonly MediaItem[],
): boolean {
  return continueWatching.some((i) => i.ratingKey === item.ratingKey) || Library.resumeMs(item) > 0;
}

function usePlay(props: HeroProps) {
  const { client, catalog, item, episodes } = props;
  const [state, setState] = useState<Finding>({ kind: "Idle" });
  /** Whether this page is still open, so an episode found after leaving it never plays. */
  const open = useRef(true);
  useEffect(() => {
    open.current = true;
    return () => {
      open.current = false;
    };
  }, []);
  const resume = resumeEpisode(item, catalog.continueWatching);
  const known =
    resume ??
    (Library.isPlayable(item)
      ? item
      : item.type === "season" && episodes.kind === "Loaded"
        ? firstToWatch(episodes.value)
        : item.type === "album" && episodes.kind === "Loaded"
          ? PlayList.first(episodes.value)
          : undefined);
  const isArtist = item.type === "artist";
  const code = resume === undefined ? undefined : Library.episodeCode(resume);
  const label = known !== undefined && Library.progress(known) !== undefined ? "Resume" : "Play";

  async function play() {
    if (known !== undefined)
      return item.type === "album" && episodes.kind === "Loaded"
        ? props.onPlay(known, episodes.value)
        : props.onPlay(known);
    if (state.kind === "Finding") return;
    setState({ kind: "Finding" });
    if (isArtist) return playArtist();
    const found = await runResult(nextEpisode(client, catalog.server, item));
    if (!open.current) return;
    if (Result.isFailure(found))
      return setState({
        kind: "Failed",
        problem: Problem.of(found.failure, { before: `${item.title} could not start.` }),
      });
    if (found.success === undefined)
      return setState({
        kind: "Failed",
        problem: Problem.say(`${item.title} has no episodes to play yet.`),
      });
    setState({ kind: "Idle" });
    props.onPlay(found.success);
  }

  /** Every song of an artist, album after album. */
  async function playArtist() {
    const found = await runResult(client.songs(catalog.server, item.ratingKey));
    if (!open.current) return;
    const [first] = Result.isSuccess(found) ? found.success : [];
    if (Result.isSuccess(found) && first !== undefined) {
      setState({ kind: "Idle" });
      return props.onPlay(first, found.success);
    }
    setState({
      kind: "Failed",
      problem: Result.isFailure(found)
        ? Problem.of(found.failure, { before: `${item.title} could not start.` })
        : Problem.say(`${item.title} has no songs to play yet.`),
    });
  }

  return {
    available: known !== undefined || isArtist || item.type === "show" || item.type === "season",
    label: code === undefined ? label : `${label} ${code}`,
    state,
    play,
  };
}

function HeroActions(props: HeroProps) {
  const { client, catalog, item } = props;
  const { server } = catalog;
  const posterActions = usePosterActions();
  const play = usePlay(props);
  const watched = useWatched(client, server, item, props.onMarked);
  const download = useDownload(client, server, item);
  const listing = useWatchlistToggle(props.watchlist, item, props.onSetWatchlist);
  const [removing, setRemoving] = useState(false);

  async function remove() {
    setRemoving(true);
    await props.onRemoveFromContinueWatching(item);
    setRemoving(false);
  }

  const watchedLabel = watched.watched ? "Mark Unwatched" : "Mark Watched";
  /** Nobody ticks off songs as they do films, so with music it is in the menu. */
  const ticksOff = watched.applies && !isMusic(item);
  const more: MenuAction[] = [];
  if (posterActions?.canQueue(item))
    more.push(
      {
        id: "next",
        label: "Play Next",
        icon: <ListStart />,
        run: () => posterActions.onQueue(item, "Next"),
      },
      {
        id: "queue",
        label: "Add to Queue",
        icon: <ListEnd />,
        run: () => posterActions.onQueue(item, "Last"),
      },
    );
  if (posterActions !== null && Playlists.typeOf(item) !== undefined)
    more.push({
      id: "playlist",
      label: "Add to Playlist",
      icon: <ListPlus />,
      run: () => posterActions.onAddToPlaylist(item),
    });
  if (listing !== undefined)
    more.push({
      id: "watchlist",
      label: listing.label,
      icon: listing.icon,
      run: () => void listing.toggle(),
      busy: listing.saving,
    });
  if (watched.applies && !ticksOff && !watched.watched)
    more.push({
      id: "watched",
      label: "Mark Watched",
      icon: <Check />,
      run: () => void watched.set(true),
    });
  if (watched.inProgress || (watched.applies && !ticksOff && watched.watched))
    more.push({
      id: "unwatched",
      label: "Mark Unwatched",
      icon: <EyeOff />,
      run: () => void watched.set(false),
    });
  if (download.available)
    more.push({
      id: "download",
      label: "Download",
      icon: <Download />,
      run: () => void download.save(),
      busy: download.state.kind === "Downloading",
    });
  if (posterActions !== null && (item.Media?.length ?? 0) > 0)
    more.push({
      id: "info",
      label: "Get Info",
      icon: <FileText />,
      run: () => posterActions.onGetInfo(item),
    });
  if (canRemoveFromContinueWatching(item, catalog.continueWatching))
    more.push({
      id: "remove",
      label: "Remove from Continue Watching",
      icon: <Trash2 />,
      run: () => void remove(),
      busy: removing,
    });

  return (
    <div className="flex flex-wrap items-center gap-2">
      {play.available ? (
        <Button
          type="button"
          size="lg"
          className="min-h-11 flex-1 lg:min-h-0 lg:flex-none"
          loading={play.state.kind === "Finding"}
          onClick={() => void play.play()}
        >
          <Play className="fill-current" />
          {play.label}
        </Button>
      ) : null}
      {canWatchTogether(item) ? (
        <Button
          type="button"
          variant="outline"
          size="lg"
          className={worded}
          title="Watch Together"
          onClick={() => props.onWatchTogether(item)}
        >
          <Users />
          <span className={words}>Watch Together</span>
        </Button>
      ) : null}
      {ticksOff ? (
        <Button
          type="button"
          variant={watched.watched ? "secondary" : "outline"}
          size="icon-lg"
          className={heroButton}
          aria-label={watchedLabel}
          title={watchedLabel}
          loading={watched.state.kind === "Saving"}
          onClick={() => void watched.set(!watched.watched)}
        >
          <Check className={watched.watched ? "text-primary" : undefined} />
        </Button>
      ) : null}
      <ShareButton
        route={Route.on(
          { kind: "Item", ratingKey: item.ratingKey },
          catalog.server.machineIdentifier,
        )}
      />
      {more.length > 0 ? <MoreMenu title={item.title} actions={more} /> : null}
      <ActionProblem problem={play.state.kind === "Failed" ? play.state.problem : undefined} />
      <ActionProblem
        problem={watched.state.kind === "Failed" ? watched.state.problem : undefined}
      />
      <ActionProblem
        problem={download.state.kind === "Failed" ? download.state.problem : undefined}
      />
    </div>
  );
}

type MenuAction = {
  readonly id: string;
  readonly label: string;
  readonly icon: ReactNode;
  readonly run: () => void;
  readonly busy?: boolean;
};

function MoreMenu(props: { readonly title: string; readonly actions: readonly MenuAction[] }) {
  const busy = props.actions.some((action) => action.busy);
  return (
    <Menu>
      <MenuTrigger
        render={
          <Button
            type="button"
            variant="outline"
            size="icon-lg"
            className={heroButton}
            aria-label={`More options for ${props.title}`}
            aria-busy={busy || undefined}
          />
        }
      >
        {busy ? <ButtonSpinner /> : <MoreHorizontal />}
      </MenuTrigger>
      <MenuPopup align="end">
        {props.actions.map((action) => (
          <MenuItem key={action.id} disabled={action.busy ?? false} onClick={action.run}>
            {action.icon}
            {action.label}
          </MenuItem>
        ))}
      </MenuPopup>
    </Menu>
  );
}

type Finding =
  | { readonly kind: "Idle" }
  | { readonly kind: "Finding" }
  | { readonly kind: "Failed"; readonly problem: Problem };

type Marking =
  | { readonly kind: "Idle" }
  | { readonly kind: "Saving" }
  | { readonly kind: "Failed"; readonly problem: Problem };

function useWatched(
  client: WebClient,
  server: VerifiedServer,
  item: MediaItem,
  onMarked: (item: MediaItem, watched: boolean) => void,
) {
  /** What the viewer just chose, until the item itself says the same. */
  const [chosen, setChosen] = useState<boolean | undefined>(undefined);
  const [state, setState] = useState<Marking>({ kind: "Idle" });
  useEffect(() => setChosen(undefined), [item]);

  async function set(target: boolean) {
    if (state.kind === "Saving") return;
    setState({ kind: "Saving" });
    const result = await runResult(
      target ? client.scrobble(server, item.ratingKey) : client.unscrobble(server, item.ratingKey),
    );
    if (Result.isFailure(result))
      return setState({
        kind: "Failed",
        problem: Problem.of(result.failure, {
          before: `${item.title} was not marked ${target ? "watched" : "unwatched"}.`,
        }),
      });
    setChosen(target);
    setState({ kind: "Idle" });
    onMarked(item, target);
  }
  const watched = chosen ?? Library.isWatched(item);
  return {
    applies: Library.canMarkWatched(item),
    watched,
    /** Partly watched: neither state of the toggle clears it, so the menu offers it. */
    inProgress: chosen === undefined && !watched && Library.hasWatchProgress(item),
    state,
    set,
  };
}

/** The item's watchlist state and toggle, or `undefined` where Plex Discover cannot list it. */
/** Whether a title is on the watchlist; `undefined` while unknown or when it cannot be listed. */
export function isListed(watchlist: WatchlistState, item: MediaItem): boolean | undefined {
  const key = Watchlist.keyOf(item);
  return watchlist.kind !== "Known" || key === undefined || item.type === "episode"
    ? undefined
    : Watchlist.has(watchlist.entries, key);
}

function useWatchlistToggle(
  watchlist: WatchlistState,
  item: MediaItem,
  onSet: (item: MediaItem, on: boolean) => Promise<boolean>,
) {
  const [saving, setSaving] = useState(false);
  const listed = isListed(watchlist, item);
  if (listed === undefined) return undefined;
  return {
    saving,
    label: listed ? "Remove from Watchlist" : "Add to Watchlist",
    icon: listed ? <BookmarkCheck /> : <Bookmark />,
    toggle: async () => {
      setSaving(true);
      await onSet(item, !listed);
      setSaving(false);
    },
  };
}

const synopsisLength = 280;

/** Phones read the summary in its own card, folded when it is long. */
function Synopsis({ summary }: { readonly summary: string }) {
  const [expanded, setExpanded] = useState(false);
  const long = summary.length > synopsisLength;
  return (
    <section aria-labelledby="details-synopsis" className="bg-card rounded-xl border p-4 lg:hidden">
      <h2 id="details-synopsis" className="mb-2 text-base font-semibold tracking-tight">
        About
      </h2>
      <p className="text-foreground/90 text-[15px] leading-7">
        {long && !expanded ? `${summary.slice(0, synopsisLength).trimEnd()}\u2026` : summary}
      </p>
      {long ? (
        <button
          type="button"
          className="text-primary mt-3 cursor-pointer text-sm font-medium hover:underline"
          onClick={() => setExpanded((value) => !value)}
        >
          {expanded ? "Show less" : "Read more"}
        </button>
      ) : null}
    </section>
  );
}

function TechnicalStrip({ item }: { readonly item: MediaItem }) {
  const rows = Facts.technical(item);
  if (rows.length === 0) return null;
  return (
    <section className="bg-card/50 grid gap-3 rounded-xl border p-4 text-sm sm:grid-cols-3 lg:max-w-3xl">
      {rows.map((row) => (
        <div key={row.label} className="flex flex-col gap-1">
          <span className="text-muted-foreground">{row.label}</span>
          <span className="font-medium">{row.value}</span>
        </div>
      ))}
    </section>
  );
}

function CastGrid({
  roles,
  onOpen,
}: {
  readonly roles: readonly MetadataRole[] | undefined;
  readonly onOpen: DetailsProps["onOpenPerson"];
}) {
  if (!roles || roles.length === 0) return null;
  return (
    <section className="flex flex-col gap-4">
      <h2 className="text-xl font-semibold tracking-tight sm:text-2xl">Cast &amp; Crew</h2>
      <div className="scrollbar-hide -mx-4 flex gap-5 overflow-x-auto px-4 pb-2 md:-mx-8 md:gap-6 md:px-8">
        {roles.slice(0, 18).map((person) => (
          <CastMember
            key={`${person.tag}-${person.role ?? "role"}`}
            person={person}
            onOpen={onOpen}
          />
        ))}
      </div>
    </section>
  );
}

/** Leads to what else they are in, if the server numbers its cast. */
function CastMember({
  person,
  onOpen,
}: {
  readonly person: MetadataRole;
  readonly onOpen: DetailsProps["onOpenPerson"];
}) {
  const hrefOf = useServerHref();
  const id = Cast.idOf(person);
  const look = "flex w-24 shrink-0 flex-col items-center gap-3 text-center";
  const face = (
    <>
      <PersonFace name={person.tag} picture={person.thumb} className="size-24" />
      <span className="flex w-full flex-col gap-2">
        <span className="line-clamp-2 text-sm leading-5 font-medium">{person.tag}</span>
        {person.role ? (
          <span className="text-muted-foreground line-clamp-3 text-xs leading-5">
            {person.role}
          </span>
        ) : null}
      </span>
    </>
  );
  // As wide as the face, so that the first one starts where everything else on the page does.
  if (id === undefined) return <div className={look}>{face}</div>;
  const route = { kind: "Person", id, name: person.tag, picture: person.thumb } as const;
  return (
    <a
      href={hrefOf(route)}
      onClick={(event) => InAppLink.follow(event, () => onOpen(route))}
      className={cn(
        look,
        "group focus-visible:ring-ring rounded-xl outline-none focus-visible:ring-2",
      )}
    >
      {face}
    </a>
  );
}

const childLabel = (item: MediaItem) =>
  item.type === "show"
    ? "seasons"
    : item.type === "season"
      ? "episodes"
      : item.type === "album"
        ? "songs"
        : item.type === "artist"
          ? "albums"
          : "items";

function ItemChildren(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly item: MediaItem;
  readonly children: Loaded<readonly MediaItem[]>;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: DetailsProps["onPlay"];
}) {
  const { item, children } = props;
  const label = childLabel(item);
  if (children.kind === "Loading") return <ChildrenSkelly of={item} label={`Loading ${label}`} />;
  if (children.kind === "Failed")
    return <LoadFailed what={`the ${label}`} problem={children.problem} />;
  if (children.value.length === 0)
    return <p className="text-muted-foreground text-sm">No {label} here yet.</p>;
  if (item.type === "show")
    return (
      <section className="flex flex-col gap-4">
        <h2 className="text-xl font-semibold tracking-tight sm:text-2xl">Seasons</h2>
        <div className="scrollbar-hide -mx-4 flex gap-2 overflow-x-auto px-4 pb-2 sm:gap-4 md:-mx-8 md:px-8">
          {children.value.map((season) => (
            <SeasonCard key={season.ratingKey} season={season} onSelect={props.onSelect} />
          ))}
        </div>
      </section>
    );
  if (item.type === "season")
    return (
      <section className="flex flex-col gap-4">
        <h2 className="text-xl font-semibold tracking-tight sm:text-2xl">
          {Format.episodeCount(children.value.length)}
        </h2>
        <div className="grid gap-3 sm:grid-cols-2 sm:gap-5 xl:grid-cols-3">
          {children.value.map((episode) => (
            <EpisodeCard
              key={episode.ratingKey}
              episode={episode}
              onSelect={props.onSelect}
              onPlay={props.onPlay}
            />
          ))}
        </div>
      </section>
    );
  if (item.type === "album")
    return (
      <section className="flex flex-col gap-4">
        <h2 className="text-xl font-semibold tracking-tight sm:text-2xl">
          {PlayList.size(children.value)}
        </h2>
        <TrackList
          of="Album"
          label={`Songs on ${item.title}`}
          songs={children.value}
          onPlay={(song) => props.onPlay(song, children.value)}
          onSelect={props.onSelect}
        />
      </section>
    );
  if (item.type === "photoalbum")
    return (
      <section className="flex flex-col gap-4">
        <h2 className="text-xl font-semibold tracking-tight sm:text-2xl">
          {Format.itemCount(children.value.length)}
        </h2>
        <ul className={gridClass} aria-label={`Photos in ${item.title}`}>
          {children.value.map((child) => (
            <li key={child.ratingKey}>
              <ItemTile item={child} onSelect={props.onSelect} onPlay={props.onPlay} />
            </li>
          ))}
        </ul>
      </section>
    );
  return (
    <OtherChildren
      title={
        item.type === "artist"
          ? Format.albumCount(children.value.length)
          : Format.itemCount(children.value.length)
      }
      items={children.value}
      onSelect={props.onSelect}
    />
  );
}

function OtherChildren(props: {
  readonly title: string;
  readonly items: readonly MediaItem[];
  readonly onSelect: (item: MediaItem) => void;
}) {
  const warm = useWarm();
  return (
    <MediaCarousel
      className="-mx-4 md:-mx-8"
      header={<h2 className="text-xl font-semibold tracking-tight sm:text-2xl">{props.title}</h2>}
    >
      {props.items.map((child) => (
        <MediaPosterCard
          key={child.ratingKey}
          title={child.title}
          subtitle={child.year === undefined ? undefined : String(child.year)}
          thumb={itemPosterThumb(child)}
          shape={child.type === "album" || child.type === "track" ? "square" : "poster"}
          onOpen={() => props.onSelect(child)}
          onRest={() => warm?.item(child)}
        />
      ))}
    </MediaCarousel>
  );
}

function SeasonCard(props: {
  readonly season: MediaItem;
  readonly onSelect: (item: MediaItem) => void;
}) {
  const { season } = props;
  const poster = useServerPicture(season.thumb ?? season.parentThumb, 300, 450);
  const hrefOf = useServerHref();
  const warm = useWarm();
  const rest = useRest(() => warm?.item(season));
  const watched =
    season.leafCount && season.viewedLeafCount
      ? Math.min(100, (season.viewedLeafCount / season.leafCount) * 100)
      : 0;
  return (
    <a
      {...rest}
      href={hrefOf({ kind: "Item", ratingKey: season.ratingKey })}
      onClick={(event) => InAppLink.follow(event, () => props.onSelect(season))}
      className={cn(
        "focus-visible:ring-ring group flex shrink-0 flex-col gap-3 rounded-xl focus-visible:ring-2 focus-visible:outline-none",
        shelfPosterWidth,
      )}
    >
      <div className="bg-muted ring-border relative aspect-2/3 overflow-hidden rounded-xl shadow-lg ring-1 transition-shadow group-hover:shadow-xl">
        <Picture
          of={poster}
          alt=""
          className="transition-transform duration-200 group-hover:scale-105"
          icon={<Play className="text-muted-foreground size-10" />}
        />
        {season.leafCount ? (
          <Badge className="absolute top-2 right-2 shadow-sm">{season.leafCount}</Badge>
        ) : null}
        {watched > 0 ? (
          <MediaProgressBar
            value={watched}
            className="absolute inset-x-0 bottom-0 h-1 bg-black/40"
            fillClassName="bg-primary"
          />
        ) : null}
      </div>
      <div className="flex flex-col gap-1">
        <h3 className="line-clamp-2 text-sm leading-5 font-medium">{season.title}</h3>
        {season.leafCount ? (
          <p className="text-muted-foreground text-xs">{Format.episodeCount(season.leafCount)}</p>
        ) : null}
      </div>
    </a>
  );
}

/** A still beside the text on phones, above it from `sm` up. */
function EpisodeCard(props: {
  readonly episode: MediaItem;
  readonly onSelect: (item: MediaItem) => void;
  readonly onPlay: (item: MediaItem) => void;
}) {
  const { episode } = props;
  const [card, near] = useNearViewport<HTMLElement>();
  const still = useServerPicture(episode.thumb ?? episode.art, 480, 270, near);
  const warm = useWarm();
  const rest = useRest(() => warm?.item(episode));
  const progress = Library.progress(episode);
  const watched = Library.isWatched(episode);
  const href = useServerHref()({ kind: "Item", ratingKey: episode.ratingKey });
  const open = (event: Parameters<typeof InAppLink.follow>[0]) =>
    InAppLink.follow(event, () => props.onSelect(episode));
  return (
    <article ref={card} {...rest} className="group flex min-w-0 gap-3 sm:flex-col">
      <div className="relative aspect-video w-[132px] shrink-0 self-start overflow-hidden rounded-lg shadow-md sm:w-full sm:rounded-xl sm:shadow-lg">
        <a
          href={href}
          onClick={open}
          aria-label={`View details for ${episode.title}`}
          className="bg-muted block size-full"
        >
          <Picture
            of={still}
            alt=""
            className="transition-transform duration-200 group-hover:scale-105"
            icon={<Play className="text-muted-foreground size-8 sm:size-10" />}
          />
          <div className="pointer-events-none absolute inset-0 bg-linear-to-t from-black/60 via-transparent to-transparent opacity-80" />
          {watched && progress === undefined ? (
            <span className="absolute top-2 right-2 flex size-5 items-center justify-center rounded-full bg-black/65 text-white">
              <Check className="size-3" aria-hidden="true" />
              <span className="sr-only">Watched</span>
            </span>
          ) : null}
          {progress === undefined ? null : (
            <MediaProgressBar
              value={progress * 100}
              className="absolute inset-x-0 bottom-0 h-1 bg-black/40"
              fillClassName="bg-primary"
            />
          )}
        </a>
        {Library.isPlayable(episode) ? (
          <Button
            type="button"
            size="icon"
            className={cn(
              "absolute top-1/2 left-1/2 size-11 -translate-x-1/2 -translate-y-1/2 rounded-full shadow-lg sm:size-12",
              "transition-opacity sm:pointer-fine:opacity-0 sm:pointer-fine:group-focus-within:opacity-100 sm:pointer-fine:group-hover:opacity-100",
            )}
            onClick={() => props.onPlay(episode)}
            aria-label={`Play ${episode.title}`}
          >
            <Play className="fill-current" />
          </Button>
        ) : null}
      </div>
      <div className="flex min-w-0 flex-1 flex-col justify-center gap-1 py-0.5 sm:justify-start sm:py-0">
        <a
          href={href}
          onClick={open}
          className="focus-visible:ring-ring rounded-sm focus-visible:ring-2 focus-visible:outline-none"
        >
          <h3 className="line-clamp-2 text-sm leading-5 font-medium">{episode.title}</h3>
        </a>
        <p className="text-muted-foreground text-xs">{Facts.episodeLine(episode)}</p>
        {episode.summary ? (
          <p className="text-muted-foreground line-clamp-2 text-xs leading-5 sm:line-clamp-3 sm:text-sm sm:leading-6">
            {episode.summary}
          </p>
        ) : null}
      </div>
    </article>
  );
}
