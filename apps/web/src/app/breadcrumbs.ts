/** The way up from the page on screen, for the header. */
import type { MediaItem } from "../client/library";
import type { AppHeaderBreadcrumb } from "../components/v1/AppHeader";
import type { Catalog } from "./Home";
import type { ItemPages } from "./items";
import { LibraryTabs } from "./LibraryView";
import type { Navigation } from "./navigation";
import type { Stage, View } from "./page";
import { Route, settingsPages } from "./router";
import type { Tab } from "./tab";

/** Up from an item: its library, then its show and season. */
function itemCrumbs(
  item: MediaItem,
  catalog: Catalog,
  nav: Navigation,
  items: ItemPages,
): readonly AppHeaderBreadcrumb[] {
  const server = catalog.server.machineIdentifier;
  const library = catalog.libraries.find(
    (l) =>
      l.section.key === String(item.librarySectionID) ||
      l.items.some((i) => i.ratingKey === item.ratingKey),
  );
  const section: View | undefined = library && {
    kind: "Section",
    sectionKey: library.section.key,
  };
  return [
    ...(library === undefined || section === undefined
      ? []
      : [
          {
            label: LibraryTabs.title(library),
            href: Route.format(Route.on(section, server)),
            onClick: () => nav.open(section),
          },
        ]),
    ...[
      { ratingKey: item.grandparentRatingKey, label: item.grandparentTitle },
      { ratingKey: item.parentRatingKey, label: item.parentTitle },
    ].flatMap(({ ratingKey, label }) =>
      ratingKey === undefined || label === undefined
        ? []
        : [
            {
              label,
              href: Route.format({ kind: "Item", ratingKey, server }),
              onClick: () => void items.openByKey(ratingKey),
            },
          ],
    ),
    { label: item.title },
  ];
}

export function breadcrumbs(
  { stage, view }: { readonly stage: Stage; readonly view: View },
  /** The open item in full, which names its library and parents. */
  detailed: MediaItem | undefined,
  /** The library a library page shows. */
  library: string | undefined,
  catalog: Catalog,
  nav: Navigation,
  items: ItemPages,
  /** Where the page was opened from. */
  tab?: Tab | undefined,
): readonly AppHeaderBreadcrumb[] {
  const item =
    stage.kind === "Details" ? stage.item : stage.kind === "Photo" ? stage.behind : undefined;
  if (item !== undefined) {
    const full = detailed?.ratingKey === item.ratingKey ? detailed : item;
    return itemCrumbs(full, catalog, nav, items);
  }
  if (stage.kind === "Together") return [{ label: "Watch Together" }];
  if (stage.kind === "Opening") return [];
  switch (view.kind) {
    case "Library":
    case "Section":
      return [{ label: library ?? "Library", isLibrary: true }];
    case "Collection":
    case "Playlist":
      // With the tabs of its library in the header, the page itself names the list.
      return [{ label: library ?? view.title, isLibrary: library !== undefined }];
    case "Hub":
      return [
        ...(tab === "Search"
          ? [
              {
                label: "Search",
                href: Route.format({ kind: "Search" }),
                // As it was left, with what was typed and how far down it was.
                onClick: () => nav.back({ kind: "Search" }),
              },
            ]
          : []),
        { label: view.title },
      ];
    case "Person":
      return [{ label: view.name }];
    case "Watchlist":
      return [{ label: "Watchlist" }];
    case "Rooms":
      return [{ label: "Watch Together" }];
    case "Search":
      return [{ label: "Search" }];
    case "Server":
      return [{ label: "Server" }];
    case "Settings":
      return [
        { label: "Settings" },
        ...settingsPages
          .filter(({ page }) => page === view.page)
          .map(({ title }) => ({ label: title })),
      ];
    case "Home":
      return [];
  }
}
