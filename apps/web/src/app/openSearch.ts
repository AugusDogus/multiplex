import { flushSync } from "react-dom";
import { useMediaQuery } from "~/hooks/use-media-query";
import type { Page, View } from "./page";
import type { Route } from "./router";

/**
 * Opens Search: a page on a phone, and a palette over any page elsewhere. The cursor is in its field
 * as the press ends: an iPhone opens the keyboard for nothing that happens later.
 */
export function useOpenSearch(page: Page, current: Route, open: (view: View) => void) {
  const isPhone = useMediaQuery("max-md");
  return () => {
    if (!isPhone) return page.openPalette();
    if (current.kind !== "Search")
      flushSync(() => {
        page.search.setText("");
        open({ kind: "Search" });
      });
    document.querySelector<HTMLElement>("[data-search-field]")?.focus({ preventScroll: true });
  };
}
