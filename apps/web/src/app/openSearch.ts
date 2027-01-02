import { useMediaQuery } from "~/hooks/use-media-query";
import type { Page, View } from "./page";
import type { Route } from "./router";

/** Opens Search: a page on a phone, and a palette over any page elsewhere. */
export function useOpenSearch(page: Page, current: Route, open: (view: View) => void) {
  const isPhone = useMediaQuery("max-md");
  return () => {
    if (!isPhone) return page.openPalette();
    // It is open already, so the viewer wants to type.
    if (current.kind === "Search")
      return document.querySelector<HTMLElement>("[data-search-field]")?.focus();
    page.search.isFocused.current = false;
    page.search.setText("");
    open({ kind: "Search" });
  };
}
