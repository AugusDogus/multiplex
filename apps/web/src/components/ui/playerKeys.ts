/** The keys that work anywhere in the player, and the wheel over it. */
import { type RefObject, useEffect, useRef } from "react";

export function usePlayerKeys(player: {
  /** Behind a lobby the player does not listen. */
  readonly hidden: boolean;
  /** Any key the player knows. */
  readonly onUse: () => void;
  readonly onPlayPause: () => void;
  readonly onSkip: (way: "Back" | "Forward") => void;
  readonly onMute: () => void;
  readonly onFullscreen: () => void;
  /** Returns whether there are subtitles to turn on or off. */
  readonly onCaptions: () => boolean;
  readonly onEscape: () => void;
}) {
  const onKey = useRef<(event: KeyboardEvent) => void>(() => {});
  onKey.current = (event) => {
    if (event.defaultPrevented || event.metaKey || event.ctrlKey || event.altKey) return;
    const target = event.target instanceof Element ? event.target : null;
    if (target?.closest("input, textarea, select, [contenteditable]")) return;
    if (player.hidden) return;
    // A modal over the player owns the keyboard.
    if (target?.closest("dialog[open]")) return;
    player.onUse();
    const onSlider = Boolean(target?.closest('[role="slider"]'));
    const onButton = Boolean(target?.closest("button"));
    switch (event.key) {
      case " ":
        // Space on a focused button activates that button instead. A slider has no use for it, and
        // keeps the focus after a click.
        if (onButton) return;
        player.onPlayPause();
        break;
      case "k":
      case "K":
        player.onPlayPause();
        break;
      case "ArrowLeft":
        if (onSlider) return;
        player.onSkip("Back");
        break;
      case "ArrowRight":
        if (onSlider) return;
        player.onSkip("Forward");
        break;
      case "j":
      case "J":
        player.onSkip("Back");
        break;
      case "l":
      case "L":
        player.onSkip("Forward");
        break;
      case "m":
      case "M":
        player.onMute();
        break;
      case "f":
      case "F":
        player.onFullscreen();
        break;
      case "c":
      case "C":
        if (!player.onCaptions()) return;
        break;
      case "Escape":
        player.onEscape();
        break;
      default:
        return;
    }
    event.preventDefault();
  };
  useEffect(() => {
    const listener = (event: KeyboardEvent) => onKey.current(event);
    window.addEventListener("keydown", listener);
    return () => window.removeEventListener("keydown", listener);
  }, []);
}

/** Turning the wheel over the player. Zooming belongs to the browser, and an open panel scrolls. */
export function usePlayerWheel(
  frame: RefObject<HTMLElement | null>,
  /** Returns whether the turn was used, which keeps the page from scrolling. */
  onTurn: (event: WheelEvent) => boolean,
) {
  const latest = useRef(onTurn);
  latest.current = onTurn;
  useEffect(() => {
    const el = frame.current;
    // React listens passively, which cannot keep the page from scrolling.
    const listener = (event: WheelEvent) => {
      const target = event.target instanceof Element ? event.target : null;
      if (event.ctrlKey || target?.closest("[data-player-panel]")) return;
      if (latest.current(event)) event.preventDefault();
    };
    el?.addEventListener("wheel", listener, { passive: false });
    return () => el?.removeEventListener("wheel", listener);
  }, []);
}
