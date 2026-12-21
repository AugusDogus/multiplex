import { Result } from "effect";
import { type FormEvent, useEffect, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { type Playlist, Playlists } from "../client/playlists";
import { Watchlist } from "../client/watchlist";
import { Img, PlayerIcon, Shelf } from "../components/ui";
import { type Catalog, canWatchTogether, ItemTile, type WatchlistState } from "./Home";
import { ListSkelly, Spinner } from "./Loading";
import { describe, runResult } from "./run";

type Load<A> =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
  | { readonly kind: "Loaded"; readonly value: A };

/** Children of a metadata item, reloaded whenever the parent changes. */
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

/** Body of the details sheet: actions for playables, seasons and episodes for shows. */
export function Details(
  props: Actions & {
    readonly client: WebClient;
    readonly catalog: Catalog;
    readonly item: MediaItem;
    readonly watchlist: WatchlistState;
    /** Watched state changed on the server; refresh anything showing progress. */
    readonly onChanged: () => void;
    /** Adds or removes the item on the Plex watchlist; resolves whether Plex accepted it. */
    readonly onSetWatchlist: (item: MediaItem, on: boolean) => Promise<boolean>;
    /** Hides the item from Continue Watching; resolves whether the server accepted it. */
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
  const metaLine = [
    item.grandparentTitle,
    Library.episodeCode(item),
    item.year === undefined ? undefined : String(item.year),
    runtime(item.duration),
  ]
    .filter(Boolean)
    .join(" · ");

  return (
    <>
      {metaLine ? <p className="web-muted">{metaLine}</p> : null}
      {item.summary ? <p className="web-synopsis">{item.summary}</p> : null}
      <div className="web-actions">
        {playable ? (
          <button
            type="button"
            className="mpx-button"
            data-variant="primary"
            onClick={() => props.onPlay(item)}
          >
            {item.viewOffset ? "▶ Resume" : "▶ Play"}
          </button>
        ) : null}
        {canWatchTogether(item) ? (
          <button
            type="button"
            className="mpx-button"
            data-variant="secondary"
            onClick={() => props.onWatchTogether(item)}
          >
            Watch Together
          </button>
        ) : null}
        {Library.canMarkWatched(item) ? (
          <WatchedToggle
            client={client}
            server={catalog.server}
            item={item}
            onChanged={props.onChanged}
          />
        ) : null}
        <RemoveFromContinueWatching
          item={item}
          listed={catalog.continueWatching.some((i) => i.ratingKey === item.ratingKey)}
          onRemove={props.onRemoveFromContinueWatching}
        />
        <WatchlistToggle watchlist={props.watchlist} item={item} onSet={props.onSetWatchlist} />
        <DownloadButton client={client} server={catalog.server} item={item} />
      </div>
      <AddToPlaylist client={client} server={catalog.server} item={item} />
      {item.type === "show" ? (
        <Seasons client={client} catalog={catalog} show={item} {...actions} />
      ) : item.type === "season" ? (
        <Episodes client={client} server={catalog.server} season={item} {...actions} />
      ) : playable ? null : (
        <Children client={client} catalog={catalog} item={item} onSelect={props.onSelect} />
      )}
    </>
  );
}

type Saving =
  | { readonly kind: "Idle" }
  | { readonly kind: "Downloading" }
  | { readonly kind: "Failed"; readonly message: string };

/** How long a saved file's `blob:` URL outlives the click that hands it to the browser. */
const releaseDownloadMs = 60_000;

/**
 * Save the original file from the server (`download=1`, so PMS sends it as an attachment). The
 * file is fetched with the server token in a header and handed to the browser as a Blob, so the
 * token never sits in a link, the address bar or browser history.
 */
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
      <button
        type="button"
        className="mpx-button"
        data-variant="secondary"
        aria-label={`Download ${item.title}`}
        disabled={state.kind === "Downloading"}
        onClick={save}
      >
        {state.kind === "Downloading" ? <Spinner /> : null}
        <span>Download</span>
      </button>
      {state.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {state.message}
        </p>
      ) : null}
    </>
  );
}

/** Mark Watched / Mark Unwatched, scrobbling the item (or every episode of a show or season). */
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
      <button
        type="button"
        className="mpx-button"
        data-variant="secondary"
        aria-pressed={watched}
        disabled={state.kind === "Saving"}
        onClick={toggle}
      >
        {watched ? "Mark Unwatched" : "Mark Watched"}
      </button>
      {state.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {state.message}
        </p>
      ) : null}
    </>
  );
}

type Pending =
  | { readonly kind: "Idle" }
  | { readonly kind: "Saving" }
  /** The server accepted the change; the control stays hidden even if the item still has progress. */
  | { readonly kind: "Done" };

/**
 * Shown for an item in Continue Watching or with a resume point. The parent updates Continue
 * Watching at once and puts it back (with a notice) if the server refuses.
 */
function RemoveFromContinueWatching(props: {
  readonly item: MediaItem;
  readonly listed: boolean;
  readonly onRemove: (item: MediaItem) => Promise<boolean>;
}) {
  const { item } = props;
  const [state, setState] = useState<Pending>({ kind: "Idle" });
  if (state.kind === "Done" || (!props.listed && Library.progress(item) === undefined)) return null;
  async function remove() {
    setState({ kind: "Saving" });
    setState({ kind: (await props.onRemove(item)) ? "Done" : "Idle" });
  }
  return (
    <button
      type="button"
      className="mpx-button"
      data-variant="secondary"
      disabled={state.kind === "Saving"}
      onClick={remove}
    >
      Remove from Continue Watching
    </button>
  );
}

/** Discover watchlists hold films and shows. */
const watchlistTypes = new Set(["movie", "show"]);

/**
 * Add to / Remove from the Plex watchlist, for titles Discover knows (a `plex://` GUID) once the
 * watchlist has loaded. The parent changes the watchlist at once and reverts it on failure.
 */
function WatchlistToggle(props: {
  readonly watchlist: WatchlistState;
  readonly item: MediaItem;
  readonly onSet: (item: MediaItem, on: boolean) => Promise<boolean>;
}) {
  const { item, watchlist } = props;
  const [saving, setSaving] = useState(false);
  const key = Watchlist.keyOf(item);
  if (watchlist.kind !== "Known" || key === undefined || !watchlistTypes.has(item.type))
    return null;
  const on = Watchlist.has(watchlist.entries, key);
  async function toggle() {
    setSaving(true);
    await props.onSet(item, !on);
    setSaving(false);
  }
  return (
    <button
      type="button"
      className="mpx-button"
      data-variant="secondary"
      aria-pressed={on}
      disabled={saving}
      onClick={toggle}
    >
      {on ? "Remove from Watchlist" : "Add to Watchlist"}
    </button>
  );
}

/** The select value that starts a new playlist instead of adding to an existing one. */
const newPlaylist = "new";

type Adding =
  | { readonly kind: "Idle" }
  | { readonly kind: "Saving" }
  | { readonly kind: "Added"; readonly title: string }
  | { readonly kind: "Failed"; readonly message: string };

/**
 * Add the item to one of the server's playlists of its type, or to a new one. Hidden for things
 * no playlist holds, and when the server's playlists cannot be listed.
 */
function AddToPlaylist(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly item: MediaItem;
}) {
  const { client, server, item } = props;
  const type = Playlists.typeOf(item);
  const [playlists, setPlaylists] = useState<Load<readonly Playlist[]>>({ kind: "Loading" });
  useEffect(() => {
    if (type === undefined) return;
    let cancelled = false;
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
  }, [client, server, type]);
  if (type === undefined || playlists.kind !== "Loaded") return null;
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

/** The playlist picker once the server's playlists are known: an existing one, or a new one. */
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
    <>
      <form
        className="web-actions"
        aria-label={`Add ${item.title} to a playlist`}
        onSubmit={submit}
      >
        <label className="web-sort">
          <span className="mpx-visually-hidden">Playlist</span>
          <select
            className="mpx-input"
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
            <option value={newPlaylist}>New playlist…</option>
          </select>
          <span className="web-sort__chevron" aria-hidden="true">
            <PlayerIcon name="chevronDown" small />
          </span>
        </label>
        {target === undefined ? (
          <input
            className="mpx-input"
            aria-label="New playlist name"
            placeholder="New playlist name"
            value={title}
            onChange={(e) => setTitle(e.target.value)}
          />
        ) : null}
        <button
          type="submit"
          className="mpx-button"
          data-variant="secondary"
          disabled={state.kind === "Saving" || (target === undefined && name === "")}
        >
          Add to playlist
        </button>
      </form>
      {state.kind === "Added" ? (
        <p className="web-muted" role="status">
          Added to {state.title}.
        </p>
      ) : null}
      {state.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {state.message} {item.title} was not added; try again.
        </p>
      ) : null}
    </>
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
      <p className="web-notice" role="alert">
        {children.message}
      </p>
    );
  return (
    <Shelf
      id={`children-${props.item.ratingKey}`}
      title={Format.itemCount(children.value.length)}
      items={children.value}
      itemKey={(i) => i.ratingKey}
      renderTile={(child, nav) => (
        <ItemTile
          server={catalog.server}
          item={child}
          channels={catalog.channels}
          onSelect={props.onSelect}
          nav={nav}
        />
      )}
    />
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
      <p className="web-notice" role="alert">
        {children.message}
      </p>
    );
  const seasons = children.value.filter((c) => c.type === "season");
  const selected = seasons.find((s) => s.ratingKey === chosen) ?? defaultSeason(seasons);
  // Shows with flattened seasons list their episodes directly.
  if (!selected)
    return (
      <Episodes
        client={client}
        server={catalog.server}
        season={props.show}
        onSelect={props.onSelect}
        onPlay={props.onPlay}
        onWatchTogether={props.onWatchTogether}
      />
    );
  return (
    <section className="web-seasons">
      <div className="web-tabs" role="tablist" aria-label="Seasons">
        {seasons.map((season) => (
          <button
            key={season.ratingKey}
            type="button"
            role="tab"
            className="web-tab"
            aria-selected={season.ratingKey === selected.ratingKey}
            onClick={() => setChosen(season.ratingKey)}
          >
            {season.title}
            {Library.isWatched(season) ? (
              <span className="web-tab__check" aria-label="watched">
                <PlayerIcon name="check" small />
              </span>
            ) : null}
          </button>
        ))}
      </div>
      <Episodes
        key={selected.ratingKey}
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
  const { server } = props;
  const children = useChildren(props.client, server, props.season.ratingKey);
  if (children.kind === "Loading")
    return <ListSkelly name="multiplex-details-episodes" count={4} label="Loading episodes" />;
  if (children.kind === "Failed")
    return (
      <p className="web-notice" role="alert">
        {children.message}
      </p>
    );
  const episodes = children.value.filter((c) => c.type === "episode");
  if (episodes.length === 0)
    return <p className="web-muted">No episodes in {props.season.title}.</p>;
  return (
    <ol className="web-episodes" aria-label={`${props.season.title} episodes`}>
      {episodes.map((episode) => (
        <EpisodeRow
          key={episode.ratingKey}
          client={props.client}
          server={server}
          episode={episode}
          onSelect={props.onSelect}
          onPlay={props.onPlay}
          onWatchTogether={props.onWatchTogether}
        />
      ))}
    </ol>
  );
}

function EpisodeRow(
  props: Actions & {
    readonly client: WebClient;
    readonly server: VerifiedServer;
    readonly episode: MediaItem;
  },
) {
  const { server, episode } = props;
  const progress = Library.progress(episode);
  const watched = Library.isWatched(episode);
  const number =
    episode.index === undefined ? undefined : `E${String(episode.index).padStart(2, "0")}`;
  return (
    <li className="web-episode">
      <button
        type="button"
        className="web-episode__art"
        aria-label={`Play ${episode.title}`}
        onClick={() => props.onPlay(episode)}
      >
        {episode.thumb ? (
          <Img
            src={Library.imageUrl(server, episode.thumb, 480, 270)}
            alt=""
            loading="lazy"
            decoding="async"
          />
        ) : null}
        {progress === undefined ? null : (
          <span className="mpx-tile__progress" aria-hidden="true">
            <span style={{ inlineSize: `${progress * 100}%` }} />
          </span>
        )}
        {watched ? (
          <span className="mpx-tile__watched" aria-hidden="true">
            <PlayerIcon name="check" small />
          </span>
        ) : null}
      </button>
      <div className="web-episode__body">
        <button
          type="button"
          className="web-episode__title"
          onClick={() => props.onSelect(episode)}
        >
          {[number, episode.title].filter(Boolean).join(" · ")}
        </button>
        <p className="web-muted">
          {[runtime(episode.duration), watched ? "Watched" : undefined].filter(Boolean).join(" · ")}
        </p>
        {episode.summary ? <p className="web-episode__summary">{episode.summary}</p> : null}
        <div className="web-actions">
          <button
            type="button"
            className="mpx-button"
            data-variant="primary"
            onClick={() => props.onPlay(episode)}
          >
            {episode.viewOffset ? "▶ Resume" : "▶ Play"}
          </button>
          {canWatchTogether(episode) ? (
            <button
              type="button"
              className="mpx-button"
              data-variant="secondary"
              onClick={() => props.onWatchTogether(episode)}
            >
              Watch Together
            </button>
          ) : null}
          <DownloadButton client={props.client} server={server} item={episode} />
        </div>
      </div>
    </li>
  );
}
