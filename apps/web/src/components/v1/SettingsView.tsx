import {
  Check,
  Monitor,
  Moon,
  RotateCcw,
  Server,
  Sun,
  Trash2,
  Upload,
  UserCheck,
} from "lucide-react";
import { useRef, useState } from "react";
import type { Session } from "~/client/auth";
import type { VerifiedServer } from "~/client/discovery";
import type { HomeUser } from "~/client/home";
import { defaultPreviews, previewColors } from "~/components/settings/theme-preview-colors";
import { ThemeSwatch } from "~/components/settings/theme-preview-circles";
import { ThemeWireframe } from "~/components/settings/theme-wireframe";
import { Badge } from "~/components/ui/badge";
import { Button } from "~/components/ui/button";
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from "~/components/ui/card";
import { Input } from "~/components/ui/input";
import { BuiltInThemes } from "~/lib/themes/built-in-themes";
import { ThemePreferences } from "~/lib/themes/theme-preferences";
import { ThemeStore, useThemePreferences } from "~/lib/themes/theme-store";
import { type ThemeMode, useTheme } from "~/lib/themes/use-theme";
import { VsCodeTheme } from "~/lib/themes/vscode-theme";
import { cn } from "~/lib/utils";

export interface SettingsViewProps {
  readonly session: Session;
  readonly server: VerifiedServer;
  readonly servers: readonly VerifiedServer[];
  readonly homeUsers: readonly HomeUser[];
  readonly onSwitchServer: (machineIdentifier: string) => void;
  readonly onSwitchProfile: (user: HomeUser, pin?: string) => Promise<string | undefined>;
  readonly onSignOut: () => void;
}

const MODES: readonly {
  readonly id: ThemeMode;
  readonly label: string;
  readonly icon: typeof Monitor;
}[] = [
  { id: "system", label: "System", icon: Monitor },
  { id: "light", label: "Light", icon: Sun },
  { id: "dark", label: "Dark", icon: Moon },
];

export function SettingsView({
  session,
  server,
  servers,
  homeUsers,
  onSwitchServer,
  onSwitchProfile,
  onSignOut,
}: SettingsViewProps) {
  const { theme, setTheme } = useTheme();
  const snapshot = useThemePreferences();
  const [importError, setImportError] = useState<string | null>(null);
  const [pinTarget, setPinTarget] = useState<HomeUser | null>(null);
  const [pinValue, setPinValue] = useState("");
  const [profileError, setProfileError] = useState<string | null>(null);
  const [switchingProfile, setSwitchingProfile] = useState(false);
  const fileInputRef = useRef<HTMLInputElement>(null);

  const prefs = snapshot.status === "ready" ? snapshot.value : ThemePreferences.empty;
  const resolvedLightTheme = ThemePreferences.resolve(prefs, "light");
  const resolvedDarkTheme = ThemePreferences.resolve(prefs, "dark");
  const lightPreview = resolvedLightTheme
    ? previewColors(resolvedLightTheme.colors)
    : defaultPreviews.light;
  const darkPreview = resolvedDarkTheme
    ? previewColors(resolvedDarkTheme.colors)
    : defaultPreviews.dark;

  function selectPalette(mode: "light" | "dark", id: string | null) {
    setImportError(null);
    const result = ThemeStore.update((current) => ({
      ok: true,
      value: ThemePreferences.select(current, mode, id),
    }));
    if (!result.ok) setImportError(result.error);
  }

  async function handleFileImport(files: FileList | null) {
    if (!files || files.length === 0) return;
    setImportError(null);
    const loaded = await Promise.all(
      Array.from(files).map(async (file) => ({ name: file.name, text: await file.text() })),
    );
    const parsed: VsCodeTheme[] = [];
    for (const entry of loaded) {
      const res = VsCodeTheme.parse(entry.text, entry.name);
      if (!res.ok) {
        setImportError(res.error);
        return;
      }
      parsed.push(res.value);
    }
    const saved = ThemeStore.update((current) =>
      ThemePreferences.installAndSelect(current, parsed),
    );
    if (!saved.ok) setImportError(saved.error);
  }

  async function submitProfile(user: HomeUser, pin?: string) {
    setProfileError(null);
    setSwitchingProfile(true);
    const err = await onSwitchProfile(user, pin);
    setSwitchingProfile(false);
    if (err) {
      setProfileError(err);
    } else {
      setPinTarget(null);
      setPinValue("");
    }
  }

  return (
    <div className="mx-auto flex w-full max-w-4xl flex-col gap-6 px-4 py-6 pb-24 md:px-6 lg:px-8">
      <div className="flex flex-col gap-1">
        <h1 className="text-2xl font-semibold tracking-tight">Appearance & Settings</h1>
        <p className="text-muted-foreground text-sm">
          Customize theme, color palette, Plex server, and Plex Home profile.
        </p>
      </div>

      {/* Mode Selector */}
      <Card>
        <CardHeader>
          <CardTitle>Color Mode</CardTitle>
          <CardDescription>Choose between light, dark, or system appearance.</CardDescription>
        </CardHeader>
        <CardContent>
          <div className="grid grid-cols-1 gap-4 sm:grid-cols-3">
            {MODES.map((entry) => {
              const Icon = entry.icon;
              const selected = theme === entry.id;
              const panes =
                entry.id === "system"
                  ? [
                      { colors: lightPreview, clip: "left" as const },
                      { colors: darkPreview, clip: "right" as const },
                    ]
                  : [{ colors: entry.id === "light" ? lightPreview : darkPreview }];
              return (
                <button
                  key={entry.id}
                  type="button"
                  aria-pressed={selected}
                  onClick={() => setTheme(entry.id)}
                  className={cn(
                    "focus-visible:ring-ring flex cursor-pointer flex-col gap-3 rounded-xl border p-3 text-left transition-colors outline-none focus-visible:ring-2",
                    selected ? "border-primary bg-accent/50" : "border-border hover:bg-accent/30",
                  )}
                >
                  <ThemeWireframe className="h-24" panes={panes} />
                  <div className="flex items-center justify-between">
                    <span className="flex items-center gap-2 text-sm font-medium">
                      <Icon className="size-4" />
                      {entry.label}
                    </span>
                    {selected ? <Check className="text-primary size-4" /> : null}
                  </div>
                </button>
              );
            })}
          </div>
        </CardContent>
      </Card>

      {/* Theme Library */}
      <Card>
        <CardHeader className="flex flex-row items-start justify-between gap-4">
          <div className="flex flex-col gap-1">
            <CardTitle>Theme Palette</CardTitle>
            <CardDescription>
              Pick independent light and dark palettes, or import a VS Code JSON color theme.
            </CardDescription>
          </div>
          <div className="flex shrink-0 items-center gap-2">
            <input
              ref={fileInputRef}
              type="file"
              accept=".json,.jsonc,application/json"
              className="hidden"
              onChange={(event) => {
                void handleFileImport(event.target.files);
                event.target.value = "";
              }}
            />
            <Button
              type="button"
              variant="outline"
              size="sm"
              onClick={() => fileInputRef.current?.click()}
            >
              <Upload className="size-3.5" />
              Import VS Code JSON
            </Button>
            {prefs.light !== null || prefs.dark !== null || prefs.themes.length > 0 ? (
              <Button
                type="button"
                variant="ghost"
                size="sm"
                onClick={() => {
                  setImportError(null);
                  ThemeStore.reset();
                }}
              >
                <RotateCcw className="size-3.5" />
                Reset
              </Button>
            ) : null}
          </div>
        </CardHeader>
        <CardContent className="flex flex-col gap-4">
          {importError ? (
            <p role="alert" className="text-destructive text-sm">
              {importError}
            </p>
          ) : null}

          <div className="grid grid-cols-1 gap-3 sm:grid-cols-2">
            {/* Default neutral palette */}
            <div className="bg-card/60 flex items-center justify-between gap-3 rounded-xl border p-3.5">
              <div className="min-w-0">
                <p className="font-medium">Default</p>
                <p className="text-muted-foreground text-xs">Neutral OKLCH monochrome</p>
              </div>
              <div className="flex items-center gap-1.5">
                <ThemeSwatch
                  name="Default"
                  mode="light"
                  colors={defaultPreviews.light}
                  selected={prefs.light === null}
                  disabled={false}
                  onSelect={() => selectPalette("light", null)}
                />
                <ThemeSwatch
                  name="Default"
                  mode="dark"
                  colors={defaultPreviews.dark}
                  selected={prefs.dark === null}
                  disabled={false}
                  onSelect={() => selectPalette("dark", null)}
                />
              </div>
            </div>

            {/* Built-in theme pairs */}
            {BuiltInThemes.pairs.map((pair) => {
              const lightTheme = pair.themes.find((entry) => entry.appearance === "light");
              const darkTheme = pair.themes.find((entry) => entry.appearance === "dark");
              if (!lightTheme || !darkTheme) return null;
              return (
                <div
                  key={pair.id}
                  className="bg-card/60 flex items-center justify-between gap-3 rounded-xl border p-3.5"
                >
                  <div className="min-w-0">
                    <p className="truncate font-medium">{pair.name}</p>
                    <p className="text-muted-foreground text-xs">Built-in palette</p>
                  </div>
                  <div className="flex items-center gap-1.5">
                    <ThemeSwatch
                      name={pair.name}
                      mode="light"
                      colors={previewColors(lightTheme.colors)}
                      selected={prefs.light === lightTheme.id}
                      disabled={false}
                      onSelect={() => selectPalette("light", lightTheme.id)}
                    />
                    <ThemeSwatch
                      name={pair.name}
                      mode="dark"
                      colors={previewColors(darkTheme.colors)}
                      selected={prefs.dark === darkTheme.id}
                      disabled={false}
                      onSelect={() => selectPalette("dark", darkTheme.id)}
                    />
                  </div>
                </div>
              );
            })}

            {/* Imported custom themes */}
            {prefs.themes.map((custom) => (
              <div
                key={custom.id}
                className="bg-card/60 flex items-center justify-between gap-3 rounded-xl border p-3.5"
              >
                <div className="min-w-0">
                  <p className="truncate font-medium">{custom.name}</p>
                  <p className="text-muted-foreground text-xs capitalize">
                    Imported · {custom.appearance}
                  </p>
                </div>
                <div className="flex items-center gap-2">
                  <ThemeSwatch
                    name={custom.name}
                    mode={custom.appearance}
                    colors={previewColors(custom.colors)}
                    selected={prefs[custom.appearance] === custom.id}
                    disabled={false}
                    onSelect={() => selectPalette(custom.appearance, custom.id)}
                  />
                  <Button
                    type="button"
                    variant="ghost"
                    size="icon-sm"
                    aria-label={`Remove ${custom.name}`}
                    onClick={() =>
                      ThemeStore.update((current) => ({
                        ok: true,
                        value: ThemePreferences.remove(current, custom.id),
                      }))
                    }
                  >
                    <Trash2 className="size-3.5" />
                  </Button>
                </div>
              </div>
            ))}
          </div>
        </CardContent>
      </Card>

      {/* Servers */}
      <Card>
        <CardHeader>
          <CardTitle>Plex Servers</CardTitle>
          <CardDescription>
            Signed in directly as {session.user.title} ({session.user.username}).
          </CardDescription>
        </CardHeader>
        <CardContent className="flex flex-col gap-2">
          {servers.map((entry) => {
            const active = entry.machineIdentifier === server.machineIdentifier;
            return (
              <button
                key={entry.machineIdentifier}
                type="button"
                aria-pressed={active}
                onClick={() => onSwitchServer(entry.machineIdentifier)}
                className={cn(
                  "flex cursor-pointer items-center justify-between gap-3 rounded-lg border px-3.5 py-2.5 text-left text-sm transition-colors",
                  active ? "border-primary bg-accent/50 font-medium" : "hover:bg-accent/30",
                )}
              >
                <span className="flex min-w-0 items-center gap-2.5">
                  <Server className="text-muted-foreground size-4 shrink-0" />
                  <span className="truncate">{entry.name}</span>
                </span>
                {active ? <Badge variant="secondary">Active</Badge> : null}
              </button>
            );
          })}
        </CardContent>
      </Card>

      {/* Plex Home Profiles */}
      {homeUsers.length > 1 ? (
        <Card>
          <CardHeader>
            <CardTitle>Plex Home Profiles</CardTitle>
            <CardDescription>Switch between managed profiles in your Plex Home.</CardDescription>
          </CardHeader>
          <CardContent className="flex flex-col gap-3">
            {profileError ? (
              <p role="alert" className="text-destructive text-sm">
                {profileError}
              </p>
            ) : null}
            <div className="grid grid-cols-1 gap-2 sm:grid-cols-2">
              {homeUsers.map((user) => {
                const isCurrent = user.id === session.user.id;
                return (
                  <button
                    key={user.id}
                    type="button"
                    disabled={switchingProfile || isCurrent}
                    onClick={() => {
                      if (user.protected) {
                        setPinTarget(user);
                        setPinValue("");
                        setProfileError(null);
                      } else {
                        void submitProfile(user);
                      }
                    }}
                    className={cn(
                      "flex cursor-pointer items-center justify-between gap-3 rounded-lg border px-3.5 py-2.5 text-left text-sm transition-colors disabled:opacity-70",
                      isCurrent ? "border-primary bg-accent/50 font-medium" : "hover:bg-accent/30",
                    )}
                  >
                    <span className="flex min-w-0 items-center gap-2.5">
                      <UserCheck className="text-muted-foreground size-4 shrink-0" />
                      <span className="truncate">{user.title}</span>
                    </span>
                    {isCurrent ? (
                      <Badge variant="secondary">Current</Badge>
                    ) : user.protected ? (
                      <Badge variant="outline">PIN</Badge>
                    ) : null}
                  </button>
                );
              })}
            </div>

            {pinTarget ? (
              <form
                className="flex flex-wrap items-center gap-2 rounded-lg border p-3"
                onSubmit={(event) => {
                  event.preventDefault();
                  void submitProfile(pinTarget, pinValue);
                }}
              >
                <span className="text-sm font-medium">PIN for {pinTarget.title}:</span>
                <Input
                  type="password"
                  inputMode="numeric"
                  maxLength={8}
                  value={pinValue}
                  onChange={(event) => setPinValue(event.target.value)}
                  className="w-36"
                  placeholder="4-digit PIN"
                  required
                />
                <Button type="submit" size="sm" loading={switchingProfile}>
                  Switch
                </Button>
                <Button type="button" size="sm" variant="ghost" onClick={() => setPinTarget(null)}>
                  Cancel
                </Button>
              </form>
            ) : null}
          </CardContent>
        </Card>
      ) : null}

      <div className="flex justify-end">
        <Button type="button" variant="destructive-outline" onClick={onSignOut}>
          Log out
        </Button>
      </div>
    </div>
  );
}
