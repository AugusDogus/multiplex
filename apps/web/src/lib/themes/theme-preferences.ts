import { Result, Schema as S } from "effect";
import { BuiltInThemes } from "./built-in-themes";
import { importedThemeSchema, type ThemeResult, type VsCodeTheme } from "./vscode-theme";

export const themeStorageKey = "multiplex-themes-v1";
export const themeStyleId = "multiplex-custom-themes";
const t3ChatSurfaceCss = "--surface-grain:var(--t3-chat-grain);--surface-grain-size:128px 128px;";

const RawPreferencesSchema = S.Struct({
  version: S.Literal(1),
  themes: S.Array(importedThemeSchema).check(S.isMaxLength(100)),
  light: S.NullOr(S.String),
  dark: S.NullOr(S.String),
});

export type ThemePreferences = S.Schema.Type<typeof RawPreferencesSchema>;

const decodeRaw = S.decodeUnknownResult(RawPreferencesSchema);

function validatePreferences(value: unknown): ThemePreferences | null {
  const decoded = decodeRaw(value);
  if (Result.isFailure(decoded)) return null;
  const prefs = decoded.success;
  const all = [...BuiltInThemes.all, ...prefs.themes];
  if (new Set(all.map((theme) => theme.id)).size !== all.length) return null;
  for (const mode of ["light", "dark"] as const) {
    const selected = prefs[mode];
    if (
      selected !== null &&
      !all.some((theme) => theme.id === selected && theme.appearance === mode)
    ) {
      return null;
    }
  }
  return prefs;
}

const empty: ThemePreferences = {
  version: 1,
  themes: [],
  light: null,
  dark: null,
};

function parse(raw: string | null): ThemeResult<ThemePreferences> {
  if (raw === null) return { ok: true, value: empty };
  try {
    const value: unknown = JSON.parse(raw);
    const valid = validatePreferences(value);
    if (valid) return { ok: true, value: valid };
  } catch {
    /* Report corrupt storage without overwriting it. */
  }
  return {
    ok: false,
    error:
      "Saved themes could not be read. Reload Multiplex or reset saved themes in Appearance. The stored data has not been overwritten.",
  };
}

function install(
  current: ThemePreferences,
  themes: readonly VsCodeTheme[],
): ThemeResult<ThemePreferences> {
  const next = { ...current, themes: [...current.themes, ...themes] };
  const valid = validatePreferences(next);
  return valid
    ? { ok: true, value: valid }
    : {
        ok: false,
        error:
          "These themes could not be saved. Multiplex supports up to 100 saved themes. Remove an unused theme and try again. Existing themes are unchanged.",
      };
}

function select(
  current: ThemePreferences,
  appearance: "light" | "dark",
  id: string | null,
): ThemePreferences {
  return { ...current, [appearance]: id };
}

function installAndSelect(
  current: ThemePreferences,
  themes: readonly VsCodeTheme[],
): ThemeResult<ThemePreferences> {
  const installed = install(current, themes);
  if (!installed.ok) return installed;
  const light = themes.find((theme) => theme.appearance === "light");
  const dark = themes.find((theme) => theme.appearance === "dark");
  return {
    ok: true,
    value: {
      ...installed.value,
      light: light?.id ?? current.light,
      dark: dark?.id ?? current.dark,
    },
  };
}

function remove(current: ThemePreferences, id: string): ThemePreferences {
  return {
    ...current,
    themes: current.themes.filter((theme) => theme.id !== id),
    light: current.light === id ? null : current.light,
    dark: current.dark === id ? null : current.dark,
  };
}

function resolve(current: ThemePreferences, mode: "light" | "dark") {
  return [...BuiltInThemes.all, ...current.themes].find(
    (entry) => entry.id === current[mode] && entry.appearance === mode,
  );
}

function css(current: ThemePreferences): string {
  return (["light", "dark"] as const)
    .map((mode) => {
      const theme = resolve(current, mode);
      if (!theme) return "";
      return `:root.${mode}{${Object.entries(theme.colors)
        .filter(([, color]) => color !== undefined)
        .map(([key, color]) => `--${key}:${color};`)
        .join("")}${theme.id === `builtin:t3-chat:${mode}` ? t3ChatSurfaceCss : ""}}`;
    })
    .join("");
}

export const ThemePreferences = {
  empty,
  parse,
  validate: validatePreferences,
  install,
  installAndSelect,
  select,
  remove,
  resolve,
  css,
} as const;
