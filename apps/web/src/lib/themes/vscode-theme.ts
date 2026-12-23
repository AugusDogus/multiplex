import { Result, Schema as S } from "effect";
import { ThemeColor } from "./theme-color";

export type ThemeResult<T> =
  | { readonly ok: true; readonly value: T }
  | { readonly ok: false; readonly error: string };

const hexPattern = /^#[\da-f]{6}$/i;
const HexColor = S.String.check(S.isPattern(hexPattern));

export const importedThemeSchema = S.Struct({
  id: S.String.check(S.isMinLength(1), S.isMaxLength(200)),
  name: S.String.check(S.isMinLength(1), S.isMaxLength(80)),
  appearance: S.Literals(["light", "dark"]),
  colors: S.Struct({
    background: HexColor,
    foreground: HexColor,
    card: HexColor,
    "card-foreground": HexColor,
    popover: HexColor,
    "popover-foreground": HexColor,
    primary: HexColor,
    "primary-foreground": HexColor,
    create: HexColor,
    "create-foreground": HexColor,
    secondary: HexColor,
    "secondary-foreground": HexColor,
    muted: HexColor,
    "muted-foreground": HexColor,
    accent: HexColor,
    "accent-foreground": HexColor,
    destructive: HexColor,
    border: HexColor,
    input: HexColor,
    ring: HexColor,
    sidebar: HexColor,
    "sidebar-foreground": HexColor,
    "sidebar-primary": HexColor,
    "sidebar-primary-foreground": HexColor,
    "sidebar-accent": HexColor,
    "sidebar-accent-foreground": HexColor,
    "sidebar-border": HexColor,
    "sidebar-ring": HexColor,
    "surface-raised": S.optional(HexColor),
    placeholder: S.optional(HexColor),
    "secondary-label": S.optional(HexColor),
    "icon-muted": S.optional(HexColor),
    "toolbar-background": S.optional(HexColor),
    "toolbar-foreground": S.optional(HexColor),
    "toolbar-border": S.optional(HexColor),
    "toolbar-control": S.optional(HexColor),
    "toolbar-control-foreground": S.optional(HexColor),
    "toolbar-control-hover": S.optional(HexColor),
    "sidebar-muted-foreground": S.optional(HexColor),
    "sidebar-control-surface": S.optional(HexColor),
    "sidebar-row-hover": S.optional(HexColor),
    "sidebar-row-active": S.optional(HexColor),
    "sidebar-row-selected": S.optional(HexColor),
    "destructive-foreground": S.optional(HexColor),
  }),
});

export type VsCodeTheme = S.Schema.Type<typeof importedThemeSchema>;

const SourceSchema = S.Struct({
  name: S.optional(S.String),
  displayName: S.optional(S.String),
  type: S.optional(S.String),
  include: S.optional(S.String),
  colors: S.Record(S.String, S.String),
});
const decodeSource = S.decodeUnknownResult(SourceSchema);

const MAX_BYTES = 1024 * 1024;

function stripJsonc(input: string): string {
  let out = "";
  let inString = false;
  let escaped = false;
  let i = 0;
  const s = input.replace(/^\uFEFF/, "");
  while (i < s.length) {
    const ch = s[i] ?? "";
    const next = s[i + 1] ?? "";
    if (inString) {
      out += ch;
      if (escaped) {
        escaped = false;
      } else if (ch === "\\") {
        escaped = true;
      } else if (ch === '"') {
        inString = false;
      }
      i += 1;
      continue;
    }
    if (ch === '"') {
      inString = true;
      out += ch;
      i += 1;
      continue;
    }
    if (ch === "/" && next === "/") {
      i += 2;
      while (i < s.length && s[i] !== "\n") i += 1;
      continue;
    }
    if (ch === "/" && next === "*") {
      i += 2;
      while (i < s.length && !(s[i] === "*" && s[i + 1] === "/")) i += 1;
      i += 2;
      continue;
    }
    out += ch;
    i += 1;
  }
  return out.replace(/,\s*([}\]])/g, "$1");
}

function fromObject(value: unknown, filename = "VS Code theme"): ThemeResult<VsCodeTheme> {
  const decoded = decodeSource(value);
  if (Result.isFailure(decoded)) {
    return { ok: false, error: "Choose a VS Code color theme containing a colors object." };
  }
  const source = decoded.success;
  if (source.include) {
    return {
      ok: false,
      error:
        "This theme depends on another file. Export a complete theme from VS Code using ‘Generate Color Theme From Current Settings’. Your current theme is unchanged.",
    };
  }
  const { colors } = source;
  const canvas = ThemeColor.parse(colors["editor.background"] ?? colors["editorPane.background"]);
  if (!canvas) {
    return {
      ok: false,
      error:
        "The theme needs a valid editor.background hex color. Export a complete color theme from VS Code and try again.",
    };
  }
  const background = { ...canvas, a: 1 };
  const type = source.type?.toLowerCase();
  const appearance: "light" | "dark" =
    type === "light" || type === "hc-light"
      ? "light"
      : type === "dark" || type === "hc-black"
        ? "dark"
        : ThemeColor.luminance(background) < 0.179
          ? "dark"
          : "light";
  const text =
    appearance === "dark" ? { r: 238, g: 238, b: 238, a: 1 } : { r: 32, g: 32, b: 32, a: 1 };
  const pick = (base: typeof background, fallback: typeof background, ...keys: string[]) => {
    for (const key of keys) {
      const color = ThemeColor.parse(colors[key]);
      if (color) return ThemeColor.flatten(color, base);
    }
    return fallback;
  };
  const mix = (base: typeof background, alpha: number) =>
    ThemeColor.flatten({ ...text, a: alpha }, base);
  const foreground = ThemeColor.readable(
    background,
    pick(background, text, "editor.foreground", "foreground"),
  );
  const card = pick(background, mix(background, 0.035), "editorWidget.background");
  const popover = pick(
    background,
    card,
    "menu.background",
    "quickInput.background",
    "dropdown.background",
  );
  const sidebar = pick(
    background,
    mix(background, 0.025),
    "sideBar.background",
    "activityBar.background",
  );
  const primary = pick(
    background,
    foreground,
    "button.background",
    "focusBorder",
    "textLink.foreground",
  );
  const primaryText = ThemeColor.readable(primary, pick(primary, foreground, "button.foreground"));
  const secondary = pick(background, mix(background, 0.08), "button.secondaryBackground");
  const accent = pick(
    background,
    mix(background, 0.1),
    "list.hoverBackground",
    "list.activeSelectionBackground",
  );
  const sidebarAccent = pick(
    sidebar,
    mix(sidebar, 0.1),
    "list.inactiveSelectionBackground",
    "list.hoverBackground",
  );
  const border = pick(
    background,
    mix(background, 0.15),
    "panel.border",
    "editorGroup.border",
    "contrastBorder",
  );
  const ring = pick(background, primary, "focusBorder");
  const hex = ThemeColor.hex;
  const readable = (base: typeof background, ...keys: string[]) =>
    hex(ThemeColor.readable(base, pick(base, foreground, ...keys)));
  const fallbackDestructive =
    appearance === "dark" ? { r: 239, g: 68, b: 68, a: 1 } : { r: 220, g: 38, b: 38, a: 1 };
  const name =
    [source.displayName, source.name, filename.replace(/(?:-color-theme)?\.jsonc?$/i, "")]
      .map((entry) => entry?.trim())
      .find((entry) => entry !== undefined && entry.length > 0)
      ?.slice(0, 80) ?? "VS Code theme";
  return {
    ok: true,
    value: {
      id: crypto.randomUUID(),
      name,
      appearance,
      colors: {
        background: hex(background),
        foreground: hex(foreground),
        card: hex(card),
        "card-foreground": readable(card, "editorWidget.foreground"),
        popover: hex(popover),
        "popover-foreground": readable(popover, "menu.foreground", "dropdown.foreground"),
        primary: hex(primary),
        "primary-foreground": hex(primaryText),
        create: hex(primary),
        "create-foreground": hex(primaryText),
        secondary: hex(secondary),
        "secondary-foreground": readable(secondary, "button.secondaryForeground"),
        muted: hex(card),
        "muted-foreground": readable(background, "descriptionForeground"),
        accent: hex(accent),
        "accent-foreground": readable(accent, "list.hoverForeground"),
        destructive: hex(
          ThemeColor.readable(
            background,
            pick(background, fallbackDestructive, "errorForeground", "editorError.foreground"),
          ),
        ),
        border: hex(border),
        input: hex(pick(background, border, "input.border", "input.background")),
        ring: hex(ring),
        sidebar: hex(sidebar),
        "sidebar-foreground": readable(sidebar, "sideBar.foreground"),
        "sidebar-primary": hex(primary),
        "sidebar-primary-foreground": hex(primaryText),
        "sidebar-accent": hex(sidebarAccent),
        "sidebar-accent-foreground": readable(
          sidebarAccent,
          "list.inactiveSelectionForeground",
          "sideBar.foreground",
        ),
        "sidebar-border": hex(pick(sidebar, border, "sideBar.border")),
        "sidebar-ring": hex(ring),
      },
    },
  };
}

function parseTheme(source: string, filename?: string): ThemeResult<VsCodeTheme> {
  if (new TextEncoder().encode(source).length > MAX_BYTES) {
    return {
      ok: false,
      error: "Theme files must be smaller than 1 MB. Export just the color theme and try again.",
    };
  }
  const json = parseJsonc(source);
  return json.ok ? fromObject(json.value, filename) : json;
}

/** JSON as VS Code writes it: comments and trailing commas allowed. */
function parseJsonc(source: string): ThemeResult<unknown> {
  try {
    return { ok: true, value: JSON.parse(stripJsonc(source)) };
  } catch {
    return {
      ok: false,
      error:
        "The theme file contains invalid JSON. Fix the file and try again. Your current theme is unchanged.",
    };
  }
}

export const VsCodeTheme = {
  parse: parseTheme,
  jsonc: parseJsonc,
  fromObject,
  maxBytes: MAX_BYTES,
} as const;
