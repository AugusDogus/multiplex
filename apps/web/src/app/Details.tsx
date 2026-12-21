import { Result } from "effect";
import { useEffect, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { Img, PlayerIcon, Shelf } from "../components/ui";
import { type Catalog, canWatchTogether, ItemTile } from "./Home";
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
    /** Watched state changed on the server; refresh anything showing progress. */
    readonly onChanged: () => void;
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
        <DownloadButton client={client} server={catalog.server} item={item} />
      </div>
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
        {state.kind === "Downloading" ? "Downloading…" : "Download"}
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

function Children(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly item: MediaItem;
  readonly onSelect: (item: MediaItem) => void;
}) {
  const { catalog } = props;
  const children = useChildren(props.client, catalog.server, props.item.ratingKey);
  if (children.kind === "Loading") return <p className="web-muted">Loading…</p>;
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
  if (children.kind === "Loading") return <p className="web-muted">Loading seasons…</p>;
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
  if (children.kind === "Loading") return <p className="web-muted">Loading episodes…</p>;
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
