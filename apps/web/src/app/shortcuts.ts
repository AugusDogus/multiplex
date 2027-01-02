/** The keys that work on every page, and the actions the search palette offers. */
import { useEffect, useRef } from "react";
import { type ThemeMode, useTheme } from "../lib/themes/use-theme";
import type { Navigation } from "./navigation";
import { home, type Page } from "./page";
import type { PaletteAction } from "./palette";

const typing = (event: KeyboardEvent) =>
  event.target instanceof Element &&
  event.target.closest("input, textarea, select, [contenteditable]") !== null;

/** ⌘K / Ctrl K toggles search anywhere; `/` opens it and `?` lists shortcuts when not typing. */
export function useShortcuts(page: Page, openSearch: () => void) {
  const latest = useRef({ page, openSearch });
  latest.current = { page, openSearch };
  useEffect(() => {
    const listener = (event: KeyboardEvent) => {
      const now = latest.current;
      if ((event.metaKey || event.ctrlKey) && !event.altKey && event.key.toLowerCase() === "k") {
        event.preventDefault();
        if (now.page.modal.kind === "Palette") now.page.closeModal();
        else now.openSearch();
        return;
      }
      if (event.metaKey || event.ctrlKey || event.altKey || event.defaultPrevented || typing(event))
        return;
      if (event.key === "/") {
        event.preventDefault();
        now.openSearch();
      } else if (event.key === "?") {
        event.preventDefault();
        now.page.setModal({ kind: "Shortcuts" });
      }
    };
    window.addEventListener("keydown", listener);
    return () => window.removeEventListener("keydown", listener);
  }, []);
}

export function usePaletteActions(
  page: Page,
  nav: Pick<Navigation, "open">,
): readonly PaletteAction[] {
  const appearance = useTheme();
  const themeAction = (theme: ThemeMode, label: string): PaletteAction => ({
    id: `theme-${theme}`,
    label,
    icon: theme,
    keywords: ["mode", "theme", "appearance"],
    current: appearance.theme === theme,
    run: () => {
      appearance.setTheme(theme);
      page.closeModal();
    },
  });
  return [
    {
      id: "home",
      label: "Go to Home",
      icon: "home",
      keywords: ["navigation"],
      run: () => nav.open(home),
    },
    {
      id: "watchlist",
      label: "Open Watchlist",
      icon: "watchlist",
      keywords: ["navigation", "saved", "later"],
      run: () => nav.open({ kind: "Watchlist" }),
    },
    {
      id: "appearance",
      label: "Appearance settings",
      icon: "settings",
      keywords: ["preferences", "colors", "themes"],
      run: () => nav.open({ kind: "Settings", page: "appearance" }),
    },
    {
      id: "playback",
      label: "Playback settings",
      icon: "settings",
      keywords: ["preferences", "quality", "audio", "subtitles", "language", "auto play"],
      run: () => nav.open({ kind: "Settings", page: "playback" }),
    },
    {
      id: "account",
      label: "Account settings",
      icon: "settings",
      keywords: ["preferences", "profile", "server", "plex pass", "billing", "email", "about"],
      run: () => nav.open({ kind: "Settings", page: "account" }),
    },
    themeAction("light", "Use light mode"),
    themeAction("dark", "Use dark mode"),
    themeAction("system", "Use system theme"),
  ];
}
