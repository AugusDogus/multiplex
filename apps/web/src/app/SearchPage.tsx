/** Search as a page of its own, on a phone. Wide windows have the palette. */
import { Clock, Search, X } from "lucide-react";
import { useEffect, useRef } from "react";
import type { BrowseValue } from "../client/browse";
import type { VerifiedServer } from "../client/discovery";
import type { WebClient } from "../client/index";
import type { Library } from "../client/library";
import { categoryPage, CategoryTile, type HubRoute, LibraryTabs } from "./LibraryView";
import { ClearRecent, FoundBody, SearchNews } from "./CommandPalette";
import type { Catalog } from "./Home";
import { tileGridClass } from "./gridClass";
import { InAppLink } from "./inAppLink";
import { useKept } from "./kept";
import { Spinner } from "./Loading";
import type { Page } from "./page";
import { FoundSkelly, TilesSkelly } from "./pageSkeletons";
import { HiddenHeading } from "./PageTitle";
import { type Found, Palette } from "./palette";
import type { Recent } from "./recentSearches";
import { Route } from "./router";
import { useFound } from "./useFound";
import { usePageCache } from "./warm";

const mostLibraries = 3;
const mostTiles = 6;
const headingClass = "text-xl font-semibold tracking-tight";

/** What most people look for. A big library lists hundreds by the alphabet, from `4-Koma manga` on. */
const wantedFirst = [
  "action",
  "comedy",
  "drama",
  "science fiction",
  "horror",
  "animation",
  "adventure",
  "fantasy",
  "thriller",
  "romance",
  "crime",
  "documentary",
  "family",
  "mystery",
];

/** The well-known categories first, then the others as the server lists them. */
export function browsedCategories(categories: readonly BrowseValue[]): readonly BrowseValue[] {
  const known = wantedFirst.flatMap(
    (name) => categories.find(({ title }) => title.trim().toLowerCase() === name) ?? [],
  );
  const others = categories.filter((category) => !known.includes(category));
  return [...known, ...others].slice(0, mostTiles);
}

const isFilmed = ({ kind }: Library) => kind === "movies" || kind === "tv";

/** The film and show libraries to browse from: the pinned ones, or all when none of them is. */
export function browsedLibraries(catalog: Catalog): readonly Library[] {
  const pinned = LibraryTabs.pinned(catalog).filter(isFilmed);
  const all = LibraryTabs.of(catalog).flatMap((tab) =>
    tab.kind === "Section" && isFilmed(tab.library) ? [tab.library] : [],
  );
  return (pinned.length > 0 ? pinned : all).slice(0, mostLibraries);
}

export function SearchPage(props: {
  readonly client: WebClient;
  /** Every connected server, all of which are searched, once they are known. */
  readonly servers: readonly VerifiedServer[] | undefined;
  /** What Home's server has, once that is known. */
  readonly catalog: Catalog | undefined;
  readonly search: Page["search"];
  readonly recent: Recent;
  /** What is under way, such as opening a result on another server. */
  readonly status?: string | null;
  readonly onSelect: (found: Found) => void;
  readonly onOpenCategory: (route: HubRoute) => void;
}) {
  const { client, catalog, search, recent } = props;
  const { text, setText, isFocused } = search;
  const query = text.trim();
  const field = useRef<HTMLInputElement>(null);
  const results = useFound(client, props.servers, text);

  // The page can be drawn anew under somebody who types, when the account has answered.
  useEffect(() => {
    if (isFocused.current) field.current?.focus();
  }, [isFocused]);

  return (
    // The bar at the bottom, and as much room above it as between two tiles.
    <div className="flex min-w-0 flex-1 flex-col pb-[calc(env(safe-area-inset-bottom)+--spacing(18))] md:pb-10">
      <HiddenHeading>Search</HiddenHeading>
      <form
        role="search"
        onSubmit={(event) => {
          event.preventDefault();
          recent.add(query);
          field.current?.blur();
        }}
        // Only the field itself is there: what scrolls shows beside it, and can be pressed.
        className="pointer-events-none sticky top-0 z-30 shrink-0 px-4 pt-3 pb-3 md:static md:px-8"
      >
        <label className="frost bg-muted/80 has-focus-visible:ring-ring pointer-events-auto flex min-h-12 cursor-text items-center gap-3 rounded-full px-4 has-focus-visible:ring-2">
          {props.status ? (
            <Spinner label={props.status} className="text-muted-foreground size-5" />
          ) : (
            <Search aria-hidden="true" className="text-muted-foreground size-5 shrink-0" />
          )}
          <input
            ref={field}
            data-search-field=""
            type="text"
            inputMode="search"
            enterKeyHint="search"
            aria-label="Search"
            placeholder="Search"
            value={text}
            spellCheck={false}
            autoComplete="off"
            onChange={(event) => setText(event.target.value)}
            onFocus={() => {
              isFocused.current = true;
            }}
            onBlur={({ target }) => {
              if (target.isConnected) isFocused.current = false;
            }}
            className="placeholder:text-muted-foreground min-w-0 flex-1 bg-transparent text-base outline-none"
          />
          {text === "" ? null : (
            <button
              type="button"
              aria-label="Clear search"
              onClick={() => {
                setText("");
                field.current?.focus();
              }}
              className="text-muted-foreground focus-visible:ring-ring relative shrink-0 rounded-full outline-none after:absolute after:-inset-3 focus-visible:ring-2"
            >
              <X className="size-5" />
            </button>
          )}
        </label>
      </form>

      <div className="flex flex-col gap-8 px-4 pt-3 md:px-8">
        {query !== "" ? (
          <FoundList
            client={client}
            query={query}
            results={results}
            onSelect={(found) => {
              recent.add(query);
              props.onSelect(found);
            }}
          />
        ) : (
          <>
            {recent.list.length === 0 ? null : (
              <section aria-labelledby="recent-searches">
                <div className="mb-1 flex items-center justify-between gap-4 text-sm">
                  <h2 id="recent-searches" className={headingClass}>
                    Recent
                  </h2>
                  <ClearRecent onClear={recent.clear} />
                </div>
                <ul>
                  {recent.list.map((words) => (
                    <li key={words} className="flex items-center">
                      <button
                        type="button"
                        onClick={() => setText(words)}
                        className="focus-visible:ring-ring flex min-h-11 min-w-0 flex-1 items-center gap-3.5 rounded-md text-left text-base outline-none focus-visible:ring-2"
                      >
                        <Clock
                          aria-hidden="true"
                          className="text-muted-foreground size-4.5 shrink-0"
                        />
                        <span className="truncate">{words}</span>
                      </button>
                      <button
                        type="button"
                        aria-label={`Remove ${words}`}
                        onClick={() => recent.remove(words)}
                        className="text-muted-foreground focus-visible:ring-ring -mr-3.5 flex size-11 shrink-0 items-center justify-center rounded-md outline-none focus-visible:ring-2"
                      >
                        <X className="size-4" />
                      </button>
                    </li>
                  ))}
                </ul>
              </section>
            )}
            {catalog === undefined ? (
              <section className="flex flex-col gap-4">
                <h2 className={headingClass}>Browse</h2>
                <TilesSkelly label="Loading what to browse" />
              </section>
            ) : (
              <BrowseSections
                client={client}
                catalog={catalog}
                onOpenCategory={props.onOpenCategory}
              />
            )}
          </>
        )}
      </div>
    </div>
  );
}

function FoundList(props: {
  readonly client: WebClient;
  readonly query: string;
  readonly results: ReturnType<typeof useFound>;
  readonly onSelect: (found: Found) => void;
}) {
  const { client, query, results } = props;
  const groups = results.kind === "Found" ? results.groups : [];
  const isNews = (results.kind === "Found" || results.kind === "Failed") && results.query === query;
  // What was found for fewer letters stays meanwhile.
  if (!isNews && groups.length === 0) return <FoundSkelly />;
  return (
    <div className="flex flex-col gap-6">
      {groups.map(({ label, found }) => (
        <section key={label} aria-label={label}>
          <h2 className={headingClass}>{label}</h2>
          <ul className="text-sm">
            {found.map((one) => {
              const href = Route.format(Palette.route(one));
              return (
                <li key={href}>
                  <a
                    href={href}
                    onClick={(event) => InAppLink.follow(event, () => props.onSelect(one))}
                    className="focus-visible:ring-ring flex min-h-14 items-center rounded-md py-2 outline-none focus-visible:ring-2"
                  >
                    <FoundBody client={client} found={one} />
                  </a>
                </li>
              );
            })}
          </ul>
        </section>
      ))}
      {isNews ? <SearchNews results={results} query={query} isEmpty={groups.length === 0} /> : null}
    </div>
  );
}

/** The categories of one library, as on its own tab. Without them it is left out. */
function useTiles(client: WebClient, catalog: Catalog, library: Library | undefined) {
  const sectionKey = library?.section.key;
  const { state } = useKept(usePageCache().categories, sectionKey, () =>
    client.categories(catalog.server, sectionKey ?? ""),
  );
  if (library === undefined || state.kind === "Failed") return [];
  if (state.kind === "Loading") return [{ library, tiles: undefined }];
  const tiles = browsedCategories(state.value);
  return tiles.length === 0 ? [] : [{ library, tiles }];
}

function BrowseSections(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly onOpenCategory: (route: HubRoute) => void;
}) {
  const { client, catalog } = props;
  const [first, second, third] = browsedLibraries(catalog);
  const sections: readonly {
    readonly library: Library;
    readonly tiles: readonly BrowseValue[] | undefined;
  }[] = [
    ...useTiles(client, catalog, first),
    ...useTiles(client, catalog, second),
    ...useTiles(client, catalog, third),
  ];
  if (sections.length === 0) return null;
  return (
    <section aria-labelledby="browse-categories" className="flex flex-col gap-4">
      <h2 id="browse-categories" className={headingClass}>
        Browse
      </h2>
      {sections.map(({ library, tiles }) => {
        const title = LibraryTabs.title(library);
        return (
          <section key={library.section.key} className="flex flex-col gap-2.5">
            <h3 className="text-muted-foreground text-sm font-medium">{title}</h3>
            {tiles === undefined ? (
              <TilesSkelly count={mostTiles} label={`Loading the categories of ${title}`} />
            ) : (
              <ul className={tileGridClass} aria-label={`${title} categories`}>
                {tiles.map((category) => {
                  const route = categoryPage(library.section.key, category);
                  return (
                    <li key={category.key}>
                      <CategoryTile
                        size="Small"
                        category={category}
                        route={route}
                        onOpen={() => props.onOpenCategory(route)}
                      />
                    </li>
                  );
                })}
              </ul>
            )}
          </section>
        );
      })}
    </section>
  );
}
