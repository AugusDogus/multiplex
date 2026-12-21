/** The appearance picked in Settings: follow the system, or force light or dark. */
export type Theme = "system" | "light" | "dark";

export const Theme = {
  all: ["system", "light", "dark"] as const,

  /** What the page shows now, from `<html data-mpx-theme>`. */
  current: (): Theme => {
    if (typeof document === "undefined") return "system";
    const shown = document.documentElement.dataset.mpxTheme;
    return shown === "light" || shown === "dark" ? shown : "system";
  },

  apply: (theme: Theme) => {
    if (theme === "system") delete document.documentElement.dataset.mpxTheme;
    else document.documentElement.dataset.mpxTheme = theme;
  },
} as const;
