import { Result } from "effect";
import { useEffect, useState } from "react";
import type { WebClient } from "../client/index";
import { type Library, LibrarySort, MediaKind, type MediaItem } from "../client/library";
import { PlayerIcon } from "../components/ui";
import { type Catalog, ItemTile, shelfTypes } from "./Home";
import { describe, runResult } from "./run";

const pageSize = 60;

type Browse =
  | { readonly kind: "Loading"; readonly items: readonly MediaItem[] }
  | { readonly kind: "Failed"; readonly items: readonly MediaItem[]; readonly message: string }
  | { readonly kind: "Loaded"; readonly items: readonly MediaItem[]; readonly totalSize: number };

/** Every item in one section, paged with "Load more", sortable, with a way back home. */
export function LibraryView(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly library: Library;
  readonly onSelect: (item: MediaItem) => void;
  readonly onBack: () => void;
}) {
  const { client, catalog, library } = props;
  const [sort, setSort] = useState<LibrarySort>("addedAt:desc");
  const [browse, setBrowse] = useState<Browse>({ kind: "Loading", items: [] });
  const [start, setStart] = useState(0);
  const [attempt, setAttempt] = useState(0);

  useEffect(() => {
    let cancelled = false;
    setBrowse((b) => ({ kind: "Loading", items: start === 0 ? [] : b.items }));
    runResult(
      client.page(catalog.server, library.section.key, { start, size: pageSize, sort }),
    ).then((result) => {
      if (cancelled) return;
      setBrowse((b) => {
        const kept = start === 0 ? [] : b.items;
        if (Result.isFailure(result))
          return { kind: "Failed", items: kept, message: describe(result.failure) };
        const seen = new Set(kept.map((i) => i.ratingKey));
        const fresh = result.success.items.filter((i) => !seen.has(i.ratingKey));
        return { kind: "Loaded", items: [...kept, ...fresh], totalSize: result.success.totalSize };
      });
    });
    return () => {
      cancelled = true;
    };
  }, [client, catalog.server, library.section.key, sort, start, attempt]);

  const shown = browse.items.filter((i) => shelfTypes[library.kind].includes(i.type));
  const title = library.section.title || MediaKind.label(library.kind);
  const more = browse.kind === "Loaded" && browse.items.length < browse.totalSize;

  return (
    <main className="web-library">
      <header className="web-library__header">
        <button
          type="button"
          className="mpx-icon-button"
          aria-label="Back to Home"
          onClick={props.onBack}
        >
          <PlayerIcon name="chevronLeft" small />
        </button>
        <h1 className="web-subtitle">{title}</h1>
        {browse.kind === "Loaded" ? (
          <span className="web-muted">
            {browse.totalSize === 1 ? "1 item" : `${browse.totalSize} items`}
          </span>
        ) : null}
        <span className="web-spacer" />
        <label className="web-sort">
          <span className="mpx-visually-hidden">Sort by</span>
          <select
            className="mpx-input"
            value={sort}
            onChange={(e) => {
              const next = LibrarySort.all.find((s) => s === e.target.value);
              if (!next) return;
              setSort(next);
              setStart(0);
            }}
          >
            {LibrarySort.all.map((option) => (
              <option key={option} value={option}>
                {LibrarySort.label(option)}
              </option>
            ))}
          </select>
        </label>
      </header>
      <ul className="web-grid" aria-label={`${title} items`}>
        {shown.map((item) => (
          <li key={item.ratingKey}>
            <ItemTile
              server={catalog.server}
              item={item}
              channels={catalog.channels}
              onSelect={props.onSelect}
            />
          </li>
        ))}
      </ul>
      {browse.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {browse.message}{" "}
          <button
            type="button"
            className="mpx-button"
            data-variant="ghost"
            onClick={() => setAttempt((a) => a + 1)}
          >
            Retry
          </button>
        </p>
      ) : null}
      {browse.kind === "Loading" ? (
        <p className="web-muted" role="status">
          Loading…
        </p>
      ) : null}
      {more ? (
        <div className="web-library__more">
          <button
            type="button"
            className="mpx-button"
            data-variant="secondary"
            onClick={() => setStart(browse.items.length)}
          >
            Load more
          </button>
        </div>
      ) : null}
    </main>
  );
}
