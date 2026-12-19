import { Result } from "effect";
import { useEffect, useRef, useState } from "react";
import type { WebClient } from "../client/index";
import type { MediaItem, SearchGroup } from "../client/library";
import { Shelf } from "../components/ui";
import { type Catalog, ItemTile } from "./Home";
import { describe, runResult } from "./run";

/** Typing pause before a query is sent, so each keystroke does not hit the server. */
const debounceMs = 250;

type Results =
  | { readonly kind: "Idle" }
  | { readonly kind: "Searching"; readonly query: string }
  | { readonly kind: "Failed"; readonly query: string; readonly message: string }
  | { readonly kind: "Found"; readonly query: string; readonly groups: readonly SearchGroup[] };

/** Debounced global search; results are grouped into shelves by kind. */
export function Search(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly onSelect: (item: MediaItem) => void;
}) {
  const { client, catalog } = props;
  const [text, setText] = useState("");
  const [results, setResults] = useState<Results>({ kind: "Idle" });
  const input = useRef<HTMLInputElement>(null);

  useEffect(() => input.current?.focus(), []);

  useEffect(() => {
    const query = text.trim();
    if (query.length === 0) {
      setResults({ kind: "Idle" });
      return;
    }
    let cancelled = false;
    const timer = setTimeout(() => {
      setResults({ kind: "Searching", query });
      runResult(client.search(catalog.server, query)).then((result) => {
        if (cancelled) return;
        setResults(
          Result.isSuccess(result)
            ? { kind: "Found", query, groups: result.success }
            : { kind: "Failed", query, message: describe(result.failure) },
        );
      });
    }, debounceMs);
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
  }, [client, catalog.server, text]);

  return (
    <div className="web-search">
      <input
        ref={input}
        className="mpx-input web-search__input"
        type="search"
        value={text}
        onChange={(e) => setText(e.target.value)}
        placeholder={`Search ${catalog.server.name}`}
        aria-label="Search movies, shows, episodes, music and photos"
      />
      {results.kind === "Searching" ? (
        <p className="web-muted" role="status">
          Searching for “{results.query}”…
        </p>
      ) : results.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {results.message}
        </p>
      ) : results.kind === "Found" && results.groups.length === 0 ? (
        <p className="web-muted" role="status">
          Nothing on {catalog.server.name} matches “{results.query}”.
        </p>
      ) : results.kind === "Found" ? (
        results.groups.map((group) => (
          <Shelf
            key={group.kind}
            id={`search-${group.kind}`}
            title={group.label}
            items={group.items}
            itemKey={(i) => i.ratingKey}
            renderTile={(item, nav) => (
              <ItemTile
                server={catalog.server}
                item={item}
                channels={catalog.channels}
                onSelect={props.onSelect}
                nav={nav}
              />
            )}
          />
        ))
      ) : null}
    </div>
  );
}
