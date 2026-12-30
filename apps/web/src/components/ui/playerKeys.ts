/** The keys that work anywhere in the player, and the wheel over it. */
import { type RefObject, useEffect, useRef } from "react";

/** A move of so many seconds, or to a place between 0, the start, and 1, the end. */
export type Jump =
  | { readonly kind: "By"; readonly seconds: number }
  | { readonly kind: "To"; readonly fraction: number };

export const Jump = {
  /** What `key` asks for, if it is one of the keys that jump. */
  ofKey: (event: Pick<KeyboardEvent, "key" | "shiftKey">): Jump | undefined => {
    if (/^[0-9]$/.test(event.key)) return { kind: "To", fraction: Number(event.key) / 10 };
    switch (event.key) {
      case "ArrowLeft":
        return event.shiftKey ? { kind: "By", seconds: -30 } : undefined;
      case "ArrowRight":
        return event.shiftKey ? { kind: "By", seconds: 30 } : undefined;
      case ",":
        return { kind: "By", seconds: -1 };
      case ".":
        return { kind: "By", seconds: 1 };
      case "Home":
        return { kind: "To", fraction: 0 };
      case "End":
        return { kind: "To", fraction: 1 };
      default:
        return undefined;
    }
  },
} as const;

export function usePlayerKeys(player: {
  /** Behind a lobby the player does not listen. */
  readonly hidden: boolean;
  /** Any key the player knows. */
  readonly onUse: () => void;
  readonly onPlayPause: () => void;
  readonly onSkip: (way: "Back" | "Forward") => void;
  readonly onVolume: (way: "Up" | "Down") => void;
  /** Moves by keys that a room does not have, where the viewer watches alone. */
  readonly onJump: ((jump: Jump) => void) | undefined;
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
    // These scroll an open menu.
    const inPanel = Boolean(target?.closest("[data-player-panel]"));
    const jump = onSlider || inPanel ? undefined : Jump.ofKey(event);
    if (jump !== undefined && player.onJump !== undefined) {
      player.onJump(jump);
      event.preventDefault();
      return;
    }
    switch (event.key) {
      case " ":
        // Space on a focused button activates that button instead. A slider has no use for it.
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
      case "ArrowUp":
        if (onSlider || inPanel) return;
        player.onVolume("Up");
        break;
      case "ArrowDown":
        if (onSlider || inPanel) return;
        player.onVolume("Down");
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
