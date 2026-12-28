// Adapted from T3 Code's theme tiles and library cards, MIT.
import { Trash2 } from "lucide-react";
import type { ReactNode } from "react";
import { Button } from "~/components/ui/button";
import { BuiltInThemes } from "~/lib/themes/built-in-themes";
import { ThemePreferences } from "~/lib/themes/theme-preferences";
import type { ResolvedTheme, ThemeMode } from "~/lib/themes/use-theme";
import type { VsCodeTheme } from "~/lib/themes/vscode-theme";
import { cn } from "~/lib/utils";
import { ThemeSwatch } from "./theme-preview-circles";
import { defaultPreviews, previewColors } from "./theme-preview-colors";
import { ThemeWireframe } from "./theme-wireframe";

const modes = [
  { id: "system", name: "System", label: "Follow the system appearance" },
  { id: "light", name: "Light", label: "Use light mode" },
  { id: "dark", name: "Dark", label: "Use dark mode" },
] as const satisfies readonly {
  readonly id: ThemeMode;
  readonly name: string;
  readonly label: string;
}[];

/** System, Light and Dark, each previewed in the palettes chosen for them. */
export function AppearanceModes(props: {
  readonly mode: ThemeMode;
  readonly preferences: ThemePreferences;
  readonly disabled: boolean;
  readonly onChange: (mode: ThemeMode) => void;
}) {
  const colors = (appearance: ResolvedTheme) => {
    const theme = ThemePreferences.resolve(props.preferences, appearance);
    return theme ? previewColors(theme.colors) : defaultPreviews[appearance];
  };
  return (
    <div
      role="group"
      aria-label="Appearance mode"
      className="grid grid-cols-[repeat(auto-fit,minmax(--spacing(18),1fr))] gap-2 sm:gap-3"
    >
      {modes.map(({ id, name, label }) => {
        const selected = props.mode === id;
        return (
          <button
            key={id}
            type="button"
            disabled={props.disabled}
            aria-label={label}
            aria-pressed={selected}
            onClick={() => props.onChange(id)}
            className={cn(
              "bg-card/60 hover:bg-accent/20 focus-visible:ring-ring flex min-w-0 cursor-pointer flex-col items-stretch gap-2 rounded-[14px] border p-1.5 outline-none focus-visible:ring-2 disabled:pointer-events-none disabled:opacity-50 sm:p-2",
              selected ? "border-ring" : "border-border/70",
            )}
          >
            <ThemeWireframe
              className="h-16 sm:h-28 lg:h-36"
              panes={
                id === "system"
                  ? [
                      { clip: "left", colors: colors("light") },
                      { clip: "right", colors: colors("dark") },
                    ]
                  : [{ colors: colors(id) }]
              }
            />
            <span
              className={cn(
                "pb-0.5 text-center text-xs font-medium",
                selected ? "text-foreground" : "text-muted-foreground",
              )}
            >
              {name}
            </span>
          </button>
        );
      })}
    </div>
  );
}

/** Every palette, chosen for light and dark independently. */
export function ThemeLibrary(props: {
  readonly preferences: ThemePreferences;
  readonly disabled: boolean;
  readonly onChoose: (appearance: ResolvedTheme, id: string | null) => void;
  readonly onRemove: (theme: VsCodeTheme) => void;
}) {
  const { preferences, disabled, onChoose } = props;
  const swatch = (name: string, theme: VsCodeTheme) => (
    <ThemeSwatch
      key={theme.id}
      name={name}
      mode={theme.appearance}
      colors={previewColors(theme.colors)}
      selected={!disabled && preferences[theme.appearance] === theme.id}
      disabled={disabled}
      onSelect={() => onChoose(theme.appearance, theme.id)}
    />
  );
  return (
    <div className="grid grid-cols-2 gap-2 xl:grid-cols-3">
      <PaletteCard name="Multiplex">
        {(["light", "dark"] as const).map((mode) => (
          <ThemeSwatch
            key={mode}
            name="Multiplex"
            mode={mode}
            colors={defaultPreviews[mode]}
            selected={!disabled && preferences[mode] === null}
            disabled={disabled}
            onSelect={() => onChoose(mode, null)}
          />
        ))}
      </PaletteCard>
      {BuiltInThemes.pairs.map((pair) => (
        <PaletteCard key={pair.id} name={pair.name}>
          {pair.themes.map((theme) => swatch(pair.name, theme))}
        </PaletteCard>
      ))}
      {preferences.themes.map((theme) => (
        <PaletteCard key={theme.id} name={theme.name} onRemove={() => props.onRemove(theme)}>
          {swatch(theme.name, theme)}
        </PaletteCard>
      ))}
    </div>
  );
}

function PaletteCard(props: {
  readonly name: string;
  readonly children: ReactNode;
  readonly onRemove?: () => void;
}) {
  return (
    <article className="border-border/70 bg-card/60 min-w-0 rounded-[14px] border">
      <div className="flex h-20 items-center justify-center gap-1.5 px-2 pt-2 sm:h-24 sm:gap-3 sm:px-3">
        {props.children}
      </div>
      <div className="flex h-10 items-center justify-between gap-2 px-3 pb-2">
        <h4 className="truncate text-sm font-medium" title={props.name}>
          {props.name}
        </h4>
        {props.onRemove ? (
          <Button
            type="button"
            variant="ghost"
            size="icon-sm"
            className="text-muted-foreground shrink-0"
            aria-label={`Remove ${props.name}`}
            onClick={props.onRemove}
          >
            <Trash2 className="size-3.5" />
          </Button>
        ) : null}
      </div>
    </article>
  );
}
