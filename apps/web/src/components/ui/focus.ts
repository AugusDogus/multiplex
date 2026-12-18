/** Pure D-pad / arrow-key navigation for shelves, kept free of the DOM so it is testable. */

export type NavKey = "ArrowLeft" | "ArrowRight" | "ArrowUp" | "ArrowDown" | "Home" | "End";

export const ShelfNav = {
  isNavKey: (key: string): key is NavKey =>
    ["ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown", "Home", "End"].includes(key),

  /** Next tile index inside a shelf; clamps at the ends rather than wrapping. */
  within: (index: number, key: NavKey, length: number): number | undefined => {
    if (length === 0) return undefined;
    switch (key) {
      case "ArrowLeft":
        return index > 0 ? index - 1 : undefined;
      case "ArrowRight":
        return index < length - 1 ? index + 1 : undefined;
      case "Home":
        return 0;
      case "End":
        return length - 1;
      default:
        return undefined;
    }
  },

  /** The shelf above or below, by document order. */
  across: (shelfIds: readonly string[], current: string, key: NavKey): string | undefined => {
    const at = shelfIds.indexOf(current);
    if (at < 0) return undefined;
    if (key === "ArrowUp") return shelfIds[at - 1];
    if (key === "ArrowDown") return shelfIds[at + 1];
    return undefined;
  },
} as const;

/** Remembers the last focused tile per shelf so vertical moves land where the user left off. */
export type FocusMemory = {
  readonly get: (shelfId: string) => number;
  readonly set: (shelfId: string, index: number) => void;
};

export const FocusMemory = {
  create: (): FocusMemory => {
    const remembered = new Map<string, number>();
    return {
      get: (shelfId) => remembered.get(shelfId) ?? 0,
      set: (shelfId, index) => {
        remembered.set(shelfId, index);
      },
    };
  },
} as const;
